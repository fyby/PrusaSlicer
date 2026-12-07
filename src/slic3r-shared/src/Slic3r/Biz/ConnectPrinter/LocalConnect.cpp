#include "Slic3r/Biz/ConnectPrinter/LocalConnect.hpp"

#include "Slic3r/Biz/Network/IHttp.hpp"
#include "Slic3r/Biz/Network/ServiceConfig.hpp"
#include "Slic3r/Log.hpp"

#include <nlohmann/json.hpp>

#include <memory>

namespace Slic3r::Biz::ConnectPrinter {

namespace {

/// Namespace of the Materials module of Prusa Connect Local, under /api/v1/modules/.
constexpr const char* MATERIALS_MODULE = "com.github.aux.prusa3d.materials";

/// Pages read at most, so a server that keeps answering "next" cannot hold the thread.
constexpr int MAX_PAGES = 50;

std::string string_at(const nlohmann::json& j, const char* key)
{
    if (j.is_object()) {
        if (auto it = j.find(key); it != j.end() && it->is_string()) {
            return it->get<std::string>();
        }
    }
    return {};
}

/// "#RRGGBBAA" or "#RRGGBB" to "#RRGGBB", anything else to empty.
std::string rgb_color(std::string color)
{
    if (color.size() == 9 && color.front() == '#') {
        color.resize(7);
    }
    return color.size() == 7 && color.front() == '#' ? color : std::string{};
}

/// The object at key of j, made an object first when it is anything else.
nlohmann::json& object_at(nlohmann::json& j, const char* key)
{
    nlohmann::json& child = j[key];
    if (!child.is_object()) {
        child = nlohmann::json::object();
    }
    return child;
}

void set_if_given(nlohmann::json& j, const char* key, const std::string& value)
{
    if (!value.empty()) {
        j[key] = value;
    }
}

} // namespace

bool connect_local_active()
{
    const Network::ServiceConfig& config = Network::ServiceConfig::instance();
    return config.is_connect_local() && !config.connect_local_server_url().empty();
}

std::string merge_local_tool_materials(
    const std::string& printer_list_body,
    const nlohmann::json& tool_rows
)
{
    if (!tool_rows.is_array() || tool_rows.empty()) {
        return printer_list_body;
    }
    nlohmann::json list;
    try {
        list = nlohmann::json::parse(printer_list_body);
    } catch (const nlohmann::json::exception& e) {
        SPDLOG_WARN("Connect Local: cannot read the printer list to add spools: {}", e.what());
        return printer_list_body;
    }
    auto printers = list.find("printers");
    if (printers == list.end() || !printers->is_array()) {
        return printer_list_body;
    }

    for (nlohmann::json& printer : *printers) {
        const std::string uuid = string_at(printer, "uuid");
        if (uuid.empty()) {
            continue;
        }
        for (const nlohmann::json& row : tool_rows) {
            if (string_at(row, "device_id") != uuid) {
                continue;
            }
            const std::string tool_id      = string_at(row, "tool_id");
            const std::string type         = string_at(row, "type");
            const std::string abbreviation = string_at(row, "abbreviation");
            const std::string uuid_of_mat  = string_at(row, "material_uuid");
            if (tool_id.empty() || (type.empty() && abbreviation.empty() && uuid_of_mat.empty())) {
                continue;
            }
            nlohmann::json& tool     = object_at(object_at(printer, "tools"), tool_id.c_str());
            nlohmann::json& material = object_at(
                object_at(object_at(tool, "material_package_instance"), "package"),
                "material"
            );
            // The cloud names the type in "type", so a module that knows only the abbreviation
            // gives that, which is what printers report as their type.
            set_if_given(material, "type", type.empty() ? abbreviation : type);
            set_if_given(material, "abbreviation", abbreviation);
            set_if_given(material, "name", string_at(row, "material_name"));
            set_if_given(material, "brand", string_at(row, "brand_name"));
            set_if_given(material, "uuid", uuid_of_mat);
            set_if_given(material, "color_rgba", string_at(row, "color_rgba"));
        }
    }
    return list.dump();
}

std::optional<LocalToolMaterial> local_tool_material(const nlohmann::json& tool_json)
{
    try {
        const nlohmann::json& mat =
            tool_json.at("material_package_instance").at("package").at("material");
        LocalToolMaterial result;
        result.type          = string_at(mat, "type");
        result.abbreviation  = string_at(mat, "abbreviation");
        result.name          = string_at(mat, "name");
        result.brand         = string_at(mat, "brand");
        result.material_uuid = string_at(mat, "uuid");
        result.color         = rgb_color(string_at(mat, "color_rgba"));
        if (result.type.empty() && result.abbreviation.empty() && result.material_uuid.empty()) {
            return std::nullopt;
        }
        return result;
    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}

std::optional<nlohmann::json> fetch_local_tool_rows(
    const std::string& server_url,
    const std::string& access_token,
    std::string& error
)
{
    nlohmann::json rows = nlohmann::json::array();
    long long offset    = 0;
    for (int page = 0; page < MAX_PAGES; ++page) {
        const std::string url = server_url + "/api/v1/modules/" + MATERIALS_MODULE
            + "/printers/tools?offset=" + std::to_string(offset);

        bool ok         = false;
        unsigned status = 0;
        std::string body;
        std::unique_ptr<Network::IHttp> http = Network::IHttp::create(
            Network::IHttp::RequestMethod::Get,
            url,
            [](Network::IHttp::Retry, bool&) {}
        );
        http->timeout_connection(5);
        http->timeout_total(20);
        if (!access_token.empty()) {
            http->header("Authorization", "Bearer " + access_token);
        }
        http->on_complete(
            [&](std::string answer, unsigned code)
            {
                ok     = true;
                status = code;
                body   = std::move(answer);
            }
        );
        http->on_error(
            [&](std::string answer, std::string message, unsigned code)
            {
                status = code;
                error  = std::move(message);
            }
        );
        http->perform_sync();

        if (!ok) {
            error = "Reading spools from the Materials module failed (" + std::to_string(status)
                + ") " + error;
            return std::nullopt;
        }

        nlohmann::json answer;
        try {
            answer = nlohmann::json::parse(body);
        } catch (const nlohmann::json::exception& e) {
            error = std::string("The Materials module answered spools that cannot be read: ")
                + e.what();
            return std::nullopt;
        }
        if (auto it = answer.find("tools"); it != answer.end() && it->is_array()) {
            for (nlohmann::json& row : *it) {
                rows.push_back(std::move(row));
            }
        }
        auto next = answer.find("next");
        if (next == answer.end() || !next->is_number_integer() || next->get<long long>() <= offset) {
            return rows;
        }
        offset = next->get<long long>();
    }
    return rows;
}

} // namespace Slic3r::Biz::ConnectPrinter
