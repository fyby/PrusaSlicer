#pragma once

#include "Slic3r/Biz/Platform/WithListeners.hpp"
#include "Slic3r/Biz/Preset/IPrinterPresetSelectorListener.hpp"
#include "Slic3r/Biz/Preset/PreferredMaterialTypes.hpp"

#include <string>
#include <vector>
#include <nlohmann/json_fwd.hpp>

namespace Slic3r::Biz {
class ProjectInteractor;
}

namespace Slic3r::Biz::Preset {

class PresetInteractor;

class PrinterPresetSelector : public WithListeners<IPrinterPresetSelectorListener>
{
public:
    PrinterPresetSelector(PresetInteractor& preset_interactor, ProjectInteractor& project_interactor);

    /**
     * @brief Selects material presets for the spools loaded in a Connect Local printer.
     *
     * A tool whose spool carries a material database uuid takes the preset ranked best for that
     * material. Any other tool keeps its preset when the type matches, else takes the Prusament,
     * then the Generic preset of the type. Colors the server knows replace the slot colors.
     */
    void select_connect_materials(const nlohmann::json& printer_json);

    /// Returns types of the materials loaded in the Connect printer for the first @p slot_count
    /// material slots.
    static PreferredMaterialTypes
    connect_material_types(const nlohmann::json& printer_json, size_t slot_count);

    /// Warns about material slots whose selected material preset doesn't have the type from
    /// @p material_types.
    void warn_material_mismatches(const PreferredMaterialTypes& material_types);

    void warn(const std::string& msg);

private:
    void warn_mismatches(const std::vector<std::string>& mismatches);

    /// Selects the preset of the slot made for the type, unless the selected one has that type.
    /// @return false when no preset of the slot has the type.
    bool select_material_of_type(size_t slot_idx, const std::string& target_type);

    /// @return false when the material is unknown or no preset of the slot matches it.
    bool select_exact_material(size_t slot_idx, const std::string& material_uuid);

private:
    PresetInteractor& m_preset_interactor;
    /// Owns the material database and the slot colors; used lazily, it is not fully built yet when this is.
    ProjectInteractor& m_project_interactor;
};

} // namespace Slic3r::Biz::Preset
