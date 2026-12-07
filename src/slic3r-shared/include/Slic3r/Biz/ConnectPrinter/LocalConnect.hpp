#pragma once

#include <optional>
#include <string>

#include <nlohmann/json_fwd.hpp>

namespace Slic3r::Biz::ConnectPrinter {

/**
 * @brief Whether the printers come from a Prusa Connect Local server.
 *
 * True in the ConnectLocal service mode with a server set. The printer list and the sign-in are
 * PrusaSlicer's own; this fork adds the spools the server's Materials module assigned to the tools.
 */
bool connect_local_active();

/// The material on one tool of a Connect printer, as the printer list json carries it.
struct LocalToolMaterial
{
    std::string type;
    std::string abbreviation;
    std::string name;
    std::string brand;
    std::string material_uuid;
    std::string color; ///< "#RRGGBB", empty when unknown
};

/**
 * @brief Writes the spools the Materials module assigned into a printer list.
 *
 * @param printer_list_body Answer of the printer list endpoint, `{"printers": [...]}`.
 * @param tool_rows         The `tools` rows of the Materials module's GET /printers/tools, each with
 *                          device_id and tool_id. A row without a material leaves its tool as the
 *                          printer reported it.
 * @return The printer list with each assigned material under
 *         tools.<tool_id>.material_package_instance.package.material, or the body unchanged when it
 *         cannot be read.
 */
std::string merge_local_tool_materials(
    const std::string& printer_list_body,
    const nlohmann::json& tool_rows
);

/// The material of one tool of a printer json, nullopt when the tool carries none.
std::optional<LocalToolMaterial> local_tool_material(const nlohmann::json& tool_json);

/**
 * @brief Reads the tool rows of every printer from the Materials module of a Connect Local
 *        server. Blocking, call it off the main thread.
 * @param server_url   Base URL of the server, without a trailing slash.
 * @param access_token Credential of the paired slicer, sent as a bearer token.
 * @param[out] error   Why it failed, when it returns nullopt.
 * @return The rows of all pages, as a json array.
 */
std::optional<nlohmann::json> fetch_local_tool_rows(
    const std::string& server_url,
    const std::string& access_token,
    std::string& error
);

} // namespace Slic3r::Biz::ConnectPrinter
