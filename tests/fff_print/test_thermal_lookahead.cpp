#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include "libslic3r/GCode/ThermalLookahead.hpp"
#include "libslic3r/PrintConfig.hpp"

using namespace Slic3r;

namespace {

std::vector<std::string> split_lines(const std::string &s)
{
    std::vector<std::string> out;
    std::istringstream in(s);
    for (std::string line; std::getline(in, line);)
        out.push_back(line);
    return out;
}

size_t index_of(const std::vector<std::string> &lines, const std::string &prefix, size_t from = 0)
{
    for (size_t i = from; i < lines.size(); ++ i)
        if (lines[i].rfind(prefix, 0) == 0)
            return i;
    return std::string::npos;
}

// n moves of 10 mm at 100 mm/s, 0.1 s each, along X.
std::string moves(int n, double &x, bool extrude)
{
    std::string s;
    for (int i = 0; i < n; ++ i) {
        x += 10.;
        s += "G1 X" + std::to_string(x) + " Y10" + (extrude ? " E0.5" : "") + "\n";
    }
    return s;
}

PrintConfig make_config()
{
    PrintConfig config;
    config.gcode_comments.value          = false;
    config.use_relative_e_distances.value = true;
    config.temperature.values             = { 240 };
    return config;
}

} // namespace

TEST_CASE("Fan spin-up lead", "[ThermalLookahead]")
{
    PrintConfig config = make_config();
    config.fan_spinup_time.value = 2.;
    REQUIRE(ThermalLookahead::active(config));
    ThermalLookahead filter(config, 0);

    double x = 0.;
    std::string layer = "G1 F6000\nM106 S100\n" + moves(50, x, true) + "M106 S255\n" + moves(30, x, true) + "M106 S100\n" + moves(30, x, true);
    std::string out = filter.process_layer(std::move(layer)) + filter.flush();
    std::vector<std::string> lines = split_lines(out);

    const size_t first  = index_of(lines, "M106 S100");
    const size_t raised = index_of(lines, "M106 S255");
    const size_t lowered = index_of(lines, "M106 S100", first + 1);
    REQUIRE(first != std::string::npos);
    REQUIRE(raised != std::string::npos);
    REQUIRE(lowered != std::string::npos);
    // Line 0 is "G1 F6000", the moves start at line 2. The first increase (0 -> 100) has nothing to move
    // across except the feed rate line.
    CHECK(first == 0);
    // The increase moved 2 s (20 moves) earlier: originally after move 50, now after move 30.
    CHECK(raised == 2 + 30);
    // The decrease stays where the cooling buffer put it: after move 80.
    CHECK(lowered == 2 + 80 + 1);
    // Nothing was lost.
    CHECK(lines.size() == 1 + 3 + 110);
}

TEST_CASE("Fan spin-up lead absorbs short dips", "[ThermalLookahead]")
{
    PrintConfig config = make_config();
    config.fan_spinup_time.value = 3.;
    ThermalLookahead filter(config, 0);

    double x = 0.;
    std::string layer = "G1 F6000\n" + moves(50, x, true) + "M106 S200\n" + moves(10, x, true) + "M106 S50\n" + moves(5, x, true) + "M106 S200\n" + moves(10, x, true);
    std::vector<std::string> lines = split_lines(filter.process_layer(std::move(layer)) + filter.flush());
    // The second increase wanted 3 s of lead. The dip to S50 lasted 0.5 s, too short for the blower to follow:
    // it is dropped, the second S200 is then redundant, and the fan simply stays at S200.
    CHECK(index_of(lines, "M106 S50") == std::string::npos);
    const size_t first = index_of(lines, "M106 S200");
    REQUIRE(first != std::string::npos);
    CHECK(index_of(lines, "M106", first + 1) == std::string::npos);
    CHECK(lines.size() == 1 + 75 + 1);
}

TEST_CASE("Fan spin-up lead stops at a faster fan command", "[ThermalLookahead]")
{
    PrintConfig config = make_config();
    config.fan_spinup_time.value = 3.;
    ThermalLookahead filter(config, 0);

    double x = 0.;
    std::string layer = "G1 F6000\nM106 S255\n" + moves(50, x, true) + "M106 S50\n" + moves(5, x, true) + "M106 S200\n" + moves(10, x, true);
    std::vector<std::string> lines = split_lines(filter.process_layer(std::move(layer)) + filter.flush());
    // The 0.5 s dip to S50 is dropped. The fan then stays at S255, so S200 is a slow-down, not a spin-up:
    // it stays where the cooling buffer put it.
    const size_t s255 = index_of(lines, "M106 S255");
    const size_t s200 = index_of(lines, "M106 S200");
    REQUIRE(s255 != std::string::npos);
    REQUIRE(s200 != std::string::npos);
    CHECK(s255 < s200);
    CHECK(index_of(lines, "M106 S50") == std::string::npos);
    CHECK(lines[s200 - 1].rfind("G1 X550.", 0) == 0);
}

TEST_CASE("Dynamic fan speed steps keep rising order", "[ThermalLookahead]")
{
    PrintConfig config = make_config();
    config.fan_spinup_time.value = 2.;
    ThermalLookahead filter(config, 0);

    double x = 0.;
    // Dynamic overhang fan speeds: down, then up in steps a few millimetres apart.
    std::string layer = "G1 F6000\nM106 S100\n" + moves(30, x, true) + "M106 S76\n" + moves(1, x, true) +
        "M106 S89\n" + moves(1, x, true) + "M106 S109\n" + moves(1, x, true) + "M106 S114\n" + moves(30, x, true);
    std::vector<std::string> lines = split_lines(filter.process_layer(std::move(layer)) + filter.flush());
    CHECK(index_of(lines, "M106 S76") == std::string::npos);
    std::vector<double> values;
    for (const std::string &l : lines)
        if (l.rfind("M106 S", 0) == 0)
            values.push_back(std::stod(l.substr(6)));
    REQUIRE(! values.empty());
    CHECK(std::is_sorted(values.begin(), values.end()));
    CHECK(values.back() == 114.);
    // S114 was after move 33; 2 s (20 moves) earlier is after move 13.
    const size_t s114 = index_of(lines, "M106 S114");
    REQUIRE(s114 != std::string::npos);
    CHECK(lines[s114 - 1].rfind("G1 X130.", 0) == 0);
}

TEST_CASE("Bridge temperature drop", "[ThermalLookahead]")
{
    PrintConfig config = make_config();
    config.bridge_temperature_drop.values  = { 10 };
    config.bridge_temperature_lead_time.value = 3.;
    config.bridge_temperature_min_time.value  = 2.;
    ThermalLookahead filter(config, 0);

    double x = 0.;
    std::string layer = "G1 F6000\n;TYPE:Solid infill\n" + moves(60, x, true) +
        ";TYPE:Bridge infill\n" + moves(40, x, true) +       // 4 s of bridge
        ";TYPE:Solid infill\n" + moves(20, x, true) +
        ";TYPE:Bridge infill\n" + moves(5, x, true) +        // 0.5 s: too short on its own
        ";TYPE:External perimeter\n" + moves(50, x, true);
    std::vector<std::string> lines = split_lines(filter.process_layer(std::move(layer)) + filter.flush());

    const size_t bridge  = index_of(lines, ";TYPE:Bridge infill");
    const size_t drop    = index_of(lines, "M104 S230");
    const size_t restore = index_of(lines, "M104 S240");
    REQUIRE(bridge != std::string::npos);
    REQUIRE(drop != std::string::npos);
    REQUIRE(restore != std::string::npos);
    // Dropped 3 s (30 moves) before the bridge starts.
    CHECK(bridge - drop == 31);
    // Restored right where the bridge ends.
    CHECK(lines[restore + 1] == ";TYPE:Solid infill");
    CHECK(restore > bridge + 40);
    // The short second bridge gets no change of its own.
    CHECK(index_of(lines, "M104", restore + 1) == std::string::npos);
}

TEST_CASE("Close bridge sections share one temperature drop", "[ThermalLookahead]")
{
    PrintConfig config = make_config();
    config.bridge_temperature_drop.values  = { 10 };
    config.bridge_temperature_lead_time.value = 3.;
    config.bridge_temperature_min_time.value  = 1.;
    ThermalLookahead filter(config, 0);

    double x = 0.;
    std::string layer = "G1 F6000\n;TYPE:Solid infill\n" + moves(50, x, true) +
        ";TYPE:Bridge infill\n" + moves(20, x, true) +
        ";TYPE:Perimeter\n" + moves(10, x, true) +           // 1 s gap
        ";TYPE:Bridge infill\n" + moves(20, x, true) +
        ";TYPE:Solid infill\n" + moves(50, x, true);
    std::vector<std::string> lines = split_lines(filter.process_layer(std::move(layer)) + filter.flush());
    size_t drops = 0, restores = 0;
    for (const std::string &l : lines) {
        drops    += l.rfind("M104 S230", 0) == 0;
        restores += l.rfind("M104 S240", 0) == 0;
    }
    CHECK(drops == 1);
    CHECK(restores == 1);
    // The restore follows the second bridge section.
    const size_t restore = index_of(lines, "M104 S240");
    CHECK(restore > index_of(lines, ";TYPE:Bridge infill", index_of(lines, ";TYPE:Perimeter")));
}

TEST_CASE("Filter is inactive by default", "[ThermalLookahead]")
{
    PrintConfig config;
    CHECK_FALSE(ThermalLookahead::active(config));
}
