#include "Slic3r/Biz/ConnectPrinter/ConnectPrinter.hpp"
#include "Slic3r/Biz/ConnectPrinter/LocalConnect.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

using namespace Slic3r::Biz::ConnectPrinter;

namespace {

constexpr const char* INDX_ID = "0439b159-a9a3-45fa-9371-b90d2f7500b2";

/// A printer list as the PrusaSlicer 3 Connector of Prusa Connect Local answers it.
std::string connector_printer_list()
{
    const nlohmann::json reported_pla = {
        {"material_package_instance", {{"package", {{"material", {{"type", "PLA"}}}}}}}
    };
    nlohmann::json printer = {
        {"uuid", INDX_ID},
        {"name", "INDX"},
        {"model", "COREONE_INDX"},
        {"base_model", "COREONE"},
        {"connect_state", "IDLE"},
        {"tools",
         {{"0", reported_pla},
          {"1", reported_pla},
          {"2", {{"material_package_instance", nullptr}}}}},
    };
    return nlohmann::json{{"printers", nlohmann::json::array({printer})}}.dump();
}

/// The tool rows of the Materials module's GET /printers/tools.
nlohmann::json materials_rows()
{
    return nlohmann::json::array({
        {{"device_id", INDX_ID},
         {"tool_id", "0"},
         {"material_uuid", "9d4a5bb8-0f43-4a4e-8b67-3a1f1f8b2c11"},
         {"material_name", "Prusament PLA Lipstick Red"},
         {"brand_name", "Prusament"},
         {"type", "PLA"},
         {"abbreviation", "PLA"},
         {"color_rgba", "#C0392BFF"},
         {"from_nfc", false}},
        // A tool with no spool assigned stays as the printer reported it.
        {{"device_id", INDX_ID}, {"tool_id", "1"}, {"from_nfc", false}},
        // A tool the printer reports empty gets the type assigned on the server.
        {{"device_id", INDX_ID}, {"tool_id", "2"}, {"abbreviation", "PETG"}, {"from_nfc", false}},
        {{"device_id", "another-printer"}, {"tool_id", "0"}, {"type", "ASA"}},
    });
}

nlohmann::json tool_of(const std::string& body, const char* tool_id)
{
    return nlohmann::json::parse(body).at("printers").at(0).at("tools").at(tool_id);
}

} // namespace

TEST_CASE("Spools of the Materials module are written into the printer list", "[LocalConnect]")
{
    const std::string body = merge_local_tool_materials(connector_printer_list(), materials_rows());

    const auto printers = parse_connect_printer_list(body);
    REQUIRE(printers.has_value());
    REQUIRE(printers->size() == 1);
    CHECK(printers->front().uuid == INDX_ID);

    const std::optional<LocalToolMaterial> t0 = local_tool_material(tool_of(body, "0"));
    REQUIRE(t0.has_value());
    CHECK(t0->type == "PLA");
    CHECK(t0->material_uuid == "9d4a5bb8-0f43-4a4e-8b67-3a1f1f8b2c11");
    CHECK(t0->name == "Prusament PLA Lipstick Red");
    CHECK(t0->brand == "Prusament");
    CHECK(t0->color == "#C0392B");

    const std::optional<LocalToolMaterial> t1 = local_tool_material(tool_of(body, "1"));
    REQUIRE(t1.has_value());
    CHECK(t1->type == "PLA");
    CHECK(t1->material_uuid.empty());
    CHECK(t1->color.empty());

    const std::optional<LocalToolMaterial> t2 = local_tool_material(tool_of(body, "2"));
    REQUIRE(t2.has_value());
    CHECK(t2->type == "PETG");
    CHECK(t2->abbreviation == "PETG");
}

TEST_CASE("A printer list that cannot take spools stays as it is", "[LocalConnect]")
{
    CHECK(merge_local_tool_materials("not json", materials_rows()) == "not json");
    CHECK(merge_local_tool_materials("{}", materials_rows()) == "{}");
    const std::string list = connector_printer_list();
    CHECK(merge_local_tool_materials(list, nlohmann::json::array()) == list);
}

TEST_CASE("A tool without material reads as none", "[LocalConnect]")
{
    CHECK_FALSE(local_tool_material(nlohmann::json::object()).has_value());
    CHECK_FALSE(local_tool_material({{"material_package_instance", nullptr}}).has_value());
    CHECK_FALSE(
        local_tool_material({{"material_package_instance", {{"package", {{"material", nlohmann::json::object()}}}}}})
            .has_value()
    );
}
