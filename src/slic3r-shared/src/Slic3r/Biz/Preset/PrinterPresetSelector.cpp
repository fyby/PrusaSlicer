#include "Slic3r/Biz/Preset/PrinterPresetSelector.hpp"

#include "Slic3r/Biz/ConnectPrinter/LocalConnect.hpp"
#include "Slic3r/Biz/MatDb/MatDbInteractor.hpp"
#include "Slic3r/Biz/Preset/PresetInteractor.hpp"
#include "Slic3r/Biz/ProjectInteractor.hpp"
#include "Slic3r/Biz/ProjectSettingsInteractor.hpp"
#include "Slic3r/Biz/I18N/I18N.hpp"
#include "Slic3r/Domain/Preset/HwConfig.hpp"

#include "Slic3r/Log.hpp"
#include "nlohmann/json.hpp"
#include "fmt/format.h"

#include <algorithm>
#include <charconv>

namespace Slic3r::Biz::Preset {

PrinterPresetSelector::PrinterPresetSelector(
    PresetInteractor& preset_interactor,
    ProjectInteractor& project_interactor
) :
    m_preset_interactor(preset_interactor),
    m_project_interactor(project_interactor)
{}

void PrinterPresetSelector::warn(const std::string& msg)
{
    this->invoke_listeners<IPrinterPresetSelectorListener>([&msg](auto* listener) {
        listener->on_printer_preset_selection_warning(msg);
    });
}

PreferredMaterialTypes PrinterPresetSelector::connect_material_types(
    const nlohmann::json& printer_json,
    size_t slot_count
)
{
    PreferredMaterialTypes material_types(slot_count);
    if (!printer_json.contains("tools") || !printer_json["tools"].is_object()) {
        return material_types;
    }

    for (const auto& [tool_key, tool_json] : printer_json["tools"].items()) {
        size_t slot_idx = 0;
        const auto [ptr, ec] =
            std::from_chars(tool_key.data(), tool_key.data() + tool_key.size(), slot_idx);
        if (ec != std::errc{} || ptr != tool_key.data() + tool_key.size()
            || slot_idx >= slot_count)
        {
            continue;
        }

        if (tool_json.contains("material_package_instance") && tool_json["material_package_instance"].is_object()) {
            const auto& mpi = tool_json["material_package_instance"];
            if (mpi.contains("package") && mpi["package"].is_object()) {
                const auto& pkg = mpi["package"];
                if (pkg.contains("material") && pkg["material"].is_object()) {
                    const auto& mat = pkg["material"];
                    if (mat.contains("type") && mat["type"].is_string()) {
                        material_types[slot_idx] = mat["type"].get<std::string>();
                    }
                }
            }
        }
    }
    return material_types;
}

void PrinterPresetSelector::warn_material_mismatches(const PreferredMaterialTypes& material_types)
{
    const auto& materials = m_preset_interactor.selected_printer_preset().materials;

    std::vector<std::string> mismatches;
    for (size_t slot_idx = 0, n = std::min(material_types.size(), materials.size());
         slot_idx < n;
         ++slot_idx)
    {
        const std::string& target_type = material_types[slot_idx];
        if (target_type.empty()) {
            continue;
        }
        const auto it = materials[slot_idx].config_box().find("filament_type");
        if (it.item && it.item->template get<std::string>() == target_type) {
            continue;
        }
        SPDLOG_WARN("Connect material sync: No matching material preset found for slot {} (Target type: {})", slot_idx, target_type);
        // TRN Warning line, first {} is the material type, second {} the slot number.
        mismatches.push_back(fmt::format(fmt::runtime(_u8L("No material profile matches {} in slot {}.")), target_type, slot_idx + 1));
    }
    warn_mismatches(mismatches);
}

void PrinterPresetSelector::warn_mismatches(const std::vector<std::string>& mismatches)
{
    if (mismatches.empty()) {
        return;
    }
    std::string msg;
    for (const std::string& mismatch : mismatches) {
        if (!msg.empty()) {
            msg += '\n';
        }
        msg += mismatch;
    }
    warn(msg);
}

bool PrinterPresetSelector::select_exact_material(size_t slot_idx, const std::string& material_uuid)
{
    if (material_uuid.empty()) {
        return false;
    }
    MatDb::MatDbInteractor& matdb = m_project_interactor.matdb_interactor();
    const std::optional<Domain::MatDb::Material> material = matdb.get_material_by_uuid(material_uuid);
    if (!material.has_value()) {
        SPDLOG_INFO("Connect material sync: material {} is not in the material database", material_uuid);
        return false;
    }
    const MatDb::PresetMatches matches =
        matdb.preset_matches(m_project_interactor.selected_project_id(), slot_idx, *material);
    if (matches.empty()) {
        SPDLOG_INFO("Connect material sync: no preset of slot {} matches {}", slot_idx, material->slug);
        return false;
    }
    SPDLOG_INFO(
        "Connect material sync: slot {} takes {} for {} (rank {})",
        slot_idx,
        matches.front().preset_name,
        material->slug,
        matches.front().rank
    );
    matdb.select_material_preset(slot_idx, *material, matches.front().preset_id);
    return true;
}

bool PrinterPresetSelector::select_material_of_type(size_t slot_idx, const std::string& target_type)
{
    const auto& selected_preset          = m_preset_interactor.selected_printer_preset();
    const std::string hw_config_id       = selected_preset.hw_config.id;
    const std::string printer_preset_id  = selected_preset.printer.id;
    const std::string print_preset_id    = selected_preset.print.id;
    const std::string current_material_id =
        slot_idx < selected_preset.materials.size() ? selected_preset.materials[slot_idx].id : std::string{};

    bool current_matches = false;
    std::string best_prusament_id;
    size_t best_prusament_len = std::string::npos;
    std::string best_generic_id;
    size_t best_generic_len = std::string::npos;
    std::string first_match_id;

    const auto& available_materials = m_preset_interactor.material_presets().at(slot_idx).items();
    for (size_t i = 0; i < available_materials.size(); ++i) {
        const PresetItem& preset = available_materials.at(i);
        for (const auto& [mat_preset, is_runtime] : m_preset_interactor.get_material_presets(
                 hw_config_id,
                 printer_preset_id,
                 print_preset_id,
                 slot_idx
             ))
        {
            if (is_runtime || mat_preset.get().id != preset.id) {
                continue;
            }
            auto it = mat_preset.get().config_box().find("filament_type");
            if (!it.item || it.item->template get<std::string>() != target_type) {
                continue;
            }
            if (preset.id == current_material_id) {
                current_matches = true;
            }
            if (first_match_id.empty()) {
                first_match_id = preset.id;
            }
            if (preset.name.starts_with("Prusament") && preset.name.length() < best_prusament_len) {
                best_prusament_len = preset.name.length();
                best_prusament_id  = preset.id;
            } else if (preset.name.starts_with("Generic") && preset.name.length() < best_generic_len) {
                best_generic_len = preset.name.length();
                best_generic_id  = preset.id;
            }
        }
    }

    if (current_matches) {
        // The preset a person picked for this material type stays.
        return true;
    }
    const std::string& matching_material_id = !best_prusament_id.empty() ? best_prusament_id
        : !best_generic_id.empty()                                       ? best_generic_id
                                                                         : first_match_id;
    if (matching_material_id.empty()) {
        return false;
    }
    m_preset_interactor.select_material_preset(slot_idx, matching_material_id);
    return true;
}

void PrinterPresetSelector::select_connect_materials(const nlohmann::json& printer_json)
{
    if (!printer_json.contains("tools") || !printer_json["tools"].is_object()) {
        return;
    }
    const auto& tools_json = printer_json["tools"];
    const size_t max_slots = m_preset_interactor.material_presets().size();

    // The color of the spool in each slot, empty where the server does not know it.
    std::vector<std::string> colors(max_slots);
    std::vector<std::string> mismatches;

    for (size_t slot_idx = 0; slot_idx < max_slots; ++slot_idx) {
        const std::string tool_key = std::to_string(slot_idx);
        if (!tools_json.contains(tool_key)) {
            continue;
        }
        const std::optional<ConnectPrinter::LocalToolMaterial> material =
            ConnectPrinter::local_tool_material(tools_json[tool_key]);
        if (!material.has_value()) {
            continue;
        }
        colors[slot_idx] = material->color;

        // A spool of a known material selects the preset made for it.
        if (select_exact_material(slot_idx, material->material_uuid)) {
            continue;
        }
        const std::string target_type =
            material->type.empty() ? material->abbreviation : material->type;
        if (target_type.empty() || select_material_of_type(slot_idx, target_type)) {
            continue;
        }
        SPDLOG_WARN("Connect material sync: No matching material preset found for slot {} (Target type: {})", slot_idx, target_type);
        // TRN Warning line, first {} is the material type, second {} the slot number.
        mismatches.push_back(fmt::format(fmt::runtime(_u8L("No material profile matches {} in slot {}.")), target_type, slot_idx + 1));
    }

    if (std::ranges::any_of(colors, [](const std::string& c) { return !c.empty(); })) {
        m_project_interactor.project_settings_interactor().set_colors_from_connect(
            m_project_interactor.selected_project_id(),
            m_project_interactor.selected_config_container_id(),
            std::move(colors)
        );
    }
    warn_mismatches(mismatches);
}

} // namespace Slic3r::Biz::Preset
