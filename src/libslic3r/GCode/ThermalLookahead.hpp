///|/ PrusaSlicer is released under the terms of the AGPLv3 or higher
///|/
#ifndef slic3r_GCode_ThermalLookahead_hpp_
#define slic3r_GCode_ThermalLookahead_hpp_

#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Slic3r {

class PrintConfig;

// A G-code filter that runs after the CoolingBuffer and schedules thermal changes ahead of the moves
// that need them, using the estimated print time of the moves in between:
//
// * Part cooling fan: every fan speed increase (M106 with a higher value than the previous fan command)
//   is moved fan_spinup_time seconds earlier, so a slow blower (CPAP, large radial fan) is already up to
//   speed when the bridge or overhang that asked for it starts. A command is never moved before an earlier
//   fan command, a tool change, a wait (M109/M190) or custom G-code.
//
// * Nozzle temperature: for bridge infill sections that take at least bridge_temperature_min_time to
//   print, the nozzle target is lowered by bridge_temperature_drop degrees bridge_temperature_lead_time
//   seconds before the section starts, and restored when it ends. Bridge sections close to each other
//   share a single drop.
//
// The filter keeps the last few seconds of G-code in a buffer, so the output lags the input. Call flush()
// after the last layer of a pipeline run.
class ThermalLookahead {
public:
    ThermalLookahead(const PrintConfig &config, unsigned int initial_extruder);

    // Does the config enable any of the features of this filter?
    static bool active(const PrintConfig &config);

    std::string process_layer(std::string &&gcode);
    std::string flush();

private:
    enum class Kind {
        Other,
        // M106 / M107.
        Fan,
        // M104 without waiting.
        Temperature,
        // Nothing is moved across: tool changes, waits, custom G-code, pauses.
        Barrier
    };
    struct Line {
        std::string text;
        double      t_start  { 0. };
        double      duration { 0. };
        Kind        kind     { Kind::Other };
        // Fan value 0-255 of a Kind::Fan line.
        double      fan      { 0. };
    };
    using LineIt = std::list<Line>::iterator;

    void        process_line(std::string_view line);
    double      estimate_duration(std::string_view line, bool &extruding);
    // Move the fan command at the back of the buffer earlier by the spin-up time.
    void        lead_fan_command();
    void        end_bridge_section(LineIt section_end);
    // Position before which a command scheduled `lead` seconds ahead of `it` is inserted.
    LineIt      lead_position(LineIt it, double lead, Kind stop_kind);
    std::string make_temperature_command(int temperature) const;
    std::string flush_old();

    // Configuration.
    bool              m_comments;
    double            m_fan_lead;
    double            m_temp_lead;
    double            m_temp_min_time;
    std::vector<int>  m_temp_drop;
    double            m_hold;

    std::list<Line>   m_lines;
    // Estimated print time at the end of the buffered G-code.
    double            m_time { 0. };

    // Parser state.
    double            m_x { 0. }, m_y { 0. }, m_z { 0. }, m_feedrate { 0. };
    bool              m_relative_e;
    unsigned int      m_extruder;
    std::string       m_role;

    // Last fan value (0-255) of the commands in the stream.
    double            m_fan { 0. };

    // Current nozzle target per extruder, as last commanded in the stream (or the configured temperature).
    std::vector<int>  m_target;
    // Bridge infill section being collected.
    bool              m_in_bridge { false };
    LineIt            m_bridge_start;
    double            m_bridge_start_time { 0. };
    double            m_bridge_time { 0. };
    // The temperature restore of the previous bridge section, if it is still buffered.
    std::optional<LineIt> m_last_restore;
    double            m_last_restore_time { 0. };
    int               m_last_restore_temp { 0 };
};

} // namespace Slic3r

#endif // slic3r_GCode_ThermalLookahead_hpp_
