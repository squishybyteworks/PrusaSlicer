///|/ PrusaSlicer is released under the terms of the AGPLv3 or higher
///|/
#include "ThermalLookahead.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>

#include "libslic3r/ExtrusionRole.hpp"
#include "libslic3r/PrintConfig.hpp"

namespace Slic3r {

namespace {

// The G-code part of a line, without the comment and surrounding white space.
std::string_view code_of(std::string_view line)
{
    if (size_t c = line.find(';'); c != std::string_view::npos)
        line = line.substr(0, c);
    while (! line.empty() && std::isspace(static_cast<unsigned char>(line.front())))
        line.remove_prefix(1);
    while (! line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
        line.remove_suffix(1);
    return line;
}

// The command word ("G1", "M106", "T0", "SET_FAN_SPEED"), upper case.
std::string command_of(std::string_view code)
{
    size_t end = 0;
    while (end < code.size() && ! std::isspace(static_cast<unsigned char>(code[end])))
        ++ end;
    std::string cmd(code.substr(0, end));
    for (char &c : cmd)
        c = char(std::toupper(static_cast<unsigned char>(c)));
    // "G01" -> "G1"
    if (cmd.size() > 2 && (cmd[0] == 'G' || cmd[0] == 'M') && cmd[1] == '0' && std::isdigit(static_cast<unsigned char>(cmd[2])))
        cmd.erase(1, 1);
    return cmd;
}

// Value of a parameter word (X, Y, Z, E, F, I, J, S, P, T) of a G-code, after the command word.
bool word_value(std::string_view code, char axis, double &value)
{
    size_t i = 0;
    while (i < code.size() && ! std::isspace(static_cast<unsigned char>(code[i])))
        ++ i;
    for (; i < code.size(); ++ i) {
        if (std::toupper(static_cast<unsigned char>(code[i])) == axis &&
            std::isspace(static_cast<unsigned char>(code[i - 1]))) {
            const char *begin = code.data() + i + 1;
            const char *end   = code.data() + code.size();
            char       *parsed_end = nullptr;
            // strtod needs a terminated string; G-code numbers are short, copy them.
            std::string number;
            for (const char *p = begin; p != end && (std::isdigit(static_cast<unsigned char>(*p)) || *p == '.' || *p == '-' || *p == '+'); ++ p)
                number += *p;
            if (number.empty())
                return false;
            value = std::strtod(number.c_str(), &parsed_end);
            return parsed_end != number.c_str();
        }
    }
    return false;
}

bool starts_with(std::string_view s, std::string_view prefix)
{
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

} // namespace

bool ThermalLookahead::active(const PrintConfig &config)
{
    if (config.fan_spinup_time.value > 0.)
        return true;
    for (int drop : config.bridge_temperature_drop.values)
        if (drop > 0)
            return true;
    return false;
}

ThermalLookahead::ThermalLookahead(const PrintConfig &config, unsigned int initial_extruder) :
    m_comments(config.gcode_comments.value),
    m_fan_lead(std::max(0., config.fan_spinup_time.value)),
    m_temp_lead(std::max(0., config.bridge_temperature_lead_time.value)),
    m_temp_min_time(std::max(0., config.bridge_temperature_min_time.value)),
    m_temp_drop(config.bridge_temperature_drop.values),
    m_relative_e(config.use_relative_e_distances.value),
    m_extruder(initial_extruder)
{
    bool temp_enabled = std::any_of(m_temp_drop.begin(), m_temp_drop.end(), [](int d) { return d > 0; });
    if (! temp_enabled)
        m_temp_lead = 0.;
    // Keep enough G-code buffered to reach back by the longest lead, plus a margin.
    m_hold = std::max(m_fan_lead, m_temp_lead) + 1.;
    m_target.assign(std::max<size_t>(config.temperature.values.size(), 1), 0);
    for (size_t i = 0; i < config.temperature.values.size(); ++ i)
        m_target[i] = config.temperature.values[i];
}

std::string ThermalLookahead::process_layer(std::string &&gcode)
{
    size_t begin = 0;
    while (begin < gcode.size()) {
        size_t end = gcode.find('\n', begin);
        if (end == std::string::npos)
            end = gcode.size();
        process_line(std::string_view(gcode).substr(begin, end - begin));
        begin = end + 1;
    }
    return flush_old();
}

std::string ThermalLookahead::flush()
{
    if (m_in_bridge)
        end_bridge_section(m_lines.end());
    std::string out;
    for (const Line &l : m_lines) {
        out += l.text;
        out += '\n';
    }
    m_lines.clear();
    m_last_restore.reset();
    return out;
}

std::string ThermalLookahead::flush_old()
{
    std::string out;
    while (! m_lines.empty()) {
        const Line &front = m_lines.front();
        const double end  = front.t_start + front.duration;
        if (m_time - end <= m_hold)
            break;
        // Keep everything a pending bridge section may still need to reach back into.
        if (m_in_bridge && (LineIt(m_lines.begin()) == m_bridge_start || end > m_bridge_start_time - m_temp_lead - 1.))
            break;
        if (m_last_restore && *m_last_restore == m_lines.begin())
            m_last_restore.reset();
        out += front.text;
        out += '\n';
        m_lines.pop_front();
    }
    return out;
}

double ThermalLookahead::estimate_duration(std::string_view code, bool &extruding)
{
    extruding = false;
    const std::string cmd = command_of(code);
    if (cmd == "G4") {
        double v = 0.;
        if (word_value(code, 'P', v))
            return std::max(0., v) * 0.001;
        if (word_value(code, 'S', v))
            return std::max(0., v);
        return 0.;
    }
    if (cmd == "M82") { m_relative_e = false; return 0.; }
    if (cmd == "M83") { m_relative_e = true;  return 0.; }
    const bool linear = cmd == "G0" || cmd == "G1";
    const bool arc    = cmd == "G2" || cmd == "G3";
    if (! linear && ! arc)
        return 0.;

    double v = 0.;
    if (word_value(code, 'F', v) && v > 0.)
        m_feedrate = v;
    double x = m_x, y = m_y, z = m_z, e = 0.;
    word_value(code, 'X', x);
    word_value(code, 'Y', y);
    word_value(code, 'Z', z);
    const bool has_e = word_value(code, 'E', e);

    double xy_len = 0.;
    if (linear) {
        xy_len = std::hypot(x - m_x, y - m_y);
    } else {
        double i = 0., j = 0.;
        word_value(code, 'I', i);
        word_value(code, 'J', j);
        const double cx = m_x + i, cy = m_y + j;
        const double r  = std::hypot(i, j);
        double a0 = std::atan2(m_y - cy, m_x - cx);
        double a1 = std::atan2(y - cy, x - cx);
        double sweep = (cmd == "G3") ? a1 - a0 : a0 - a1;
        while (sweep <= 0.)
            sweep += 2. * M_PI;
        xy_len = r * sweep;
    }
    const double len = std::hypot(xy_len, z - m_z);
    m_x = x; m_y = y; m_z = z;
    // Only XY moves with positive extrusion count as printing (relative E; with absolute E any XY move with E is printing).
    extruding = has_e && xy_len > 0. && (! m_relative_e || e > 0.);
    if (m_feedrate <= 0.)
        return 0.;
    const double dist = len > 0. ? len : (has_e ? std::abs(m_relative_e ? e : 0.) : 0.);
    return dist / (m_feedrate / 60.);
}

void ThermalLookahead::process_line(std::string_view line)
{
    const std::string_view code = code_of(line);

    // Extrusion role tags are emitted for the G-code viewer, the bridge sections are recognized by them.
    if (starts_with(line, ";TYPE:")) {
        std::string role(line.substr(6));
        while (! role.empty() && std::isspace(static_cast<unsigned char>(role.back())))
            role.pop_back();
        const bool bridge = role == gcode_extrusion_role_to_string(GCodeExtrusionRole::BridgeInfill);
        if (m_in_bridge && ! bridge)
            end_bridge_section(m_lines.end());
        m_lines.push_back({ std::string(line), m_time, 0., Kind::Other });
        if (bridge && ! m_in_bridge) {
            m_in_bridge         = true;
            m_bridge_start      = std::prev(m_lines.end());
            m_bridge_start_time = m_time;
            m_bridge_time       = 0.;
        }
        m_role = std::move(role);
        return;
    }

    Kind   kind     = Kind::Other;
    double duration = 0.;
    bool   extruding = false;
    if (! code.empty()) {
        const std::string cmd = command_of(code);
        if (cmd == "M106" || cmd == "M107") {
            kind = Kind::Fan;
        } else if (cmd == "M104") {
            kind = Kind::Temperature;
        } else if (cmd == "M109" || cmd == "M190" || cmd == "M191" || cmd == "M600" || cmd == "M601" ||
                   cmd == "M0" || cmd == "M1" || cmd == "M25" || cmd == "G28" || cmd == "G29") {
            kind = Kind::Barrier;
        } else if (cmd[0] == 'T' && cmd.size() > 1 && std::isdigit(static_cast<unsigned char>(cmd[1]))) {
            kind = Kind::Barrier;
            m_extruder = unsigned(std::atoi(cmd.c_str() + 1));
        } else if (cmd[0] != 'G' && cmd[0] != 'M') {
            // Firmware macros (PAUSE, SET_FAN_SPEED, ...) may do anything.
            kind = Kind::Barrier;
        } else {
            duration = estimate_duration(code, extruding);
        }

        if (kind == Kind::Temperature || (kind == Kind::Barrier && (command_of(code) == "M109"))) {
            double s = 0., t = -1.;
            if (word_value(code, 'S', s)) {
                const unsigned int ext = word_value(code, 'T', t) && t >= 0. ? unsigned(t) : m_extruder;
                if (ext >= m_target.size())
                    m_target.resize(ext + 1, 0);
                // A temperature change inside a bridge section ends it: the user or the slicer wants that temperature.
                if (m_in_bridge)
                    end_bridge_section(m_lines.end());
                m_target[ext] = int(std::lround(s));
            }
        } else if (kind == Kind::Barrier && m_in_bridge) {
            end_bridge_section(m_lines.end());
        }
    }

    double fan = 0.;
    if (kind == Kind::Fan && (command_of(code) == "M107" || ! word_value(code, 'S', fan)))
        fan = 0.;
    m_lines.push_back({ std::string(line), m_time, duration, kind, fan });
    m_time += duration;
    if (m_in_bridge && extruding)
        m_bridge_time += duration;

    if (kind == Kind::Fan) {
        if (fan > m_fan + 0.5 && m_fan_lead > 0.)
            lead_fan_command();
        m_fan = fan;
    }
}

ThermalLookahead::LineIt ThermalLookahead::lead_position(LineIt it, double lead, Kind stop_kind)
{
    double acc = 0.;
    while (it != m_lines.begin()) {
        LineIt prev = std::prev(it);
        if (prev->kind == stop_kind || prev->kind == Kind::Barrier)
            break;
        if (m_last_restore && prev == *m_last_restore)
            break;
        acc += prev->duration;
        it = prev;
        if (acc >= lead - 1e-6)
            break;
    }
    return it;
}

void ThermalLookahead::lead_fan_command()
{
    LineIt cmd = std::prev(m_lines.end());
    // Walk back by the spin-up time. Lower fan commands on the way (short dips, e.g. from dynamic overhang
    // fan speeds) are dropped: a slow blower can't follow them, and keeping them would cut the spin-up short.
    // Stop at a command that runs the fan at least as fast, a barrier, or the start of the buffer.
    LineIt pos = cmd;
    double acc = 0.;
    while (pos != m_lines.begin()) {
        LineIt prev = std::prev(pos);
        if (prev->kind == Kind::Barrier)
            break;
        if (prev->kind == Kind::Fan) {
            if (prev->fan + 0.5 >= cmd->fan)
                break;
            m_lines.erase(prev);
            continue;
        }
        acc += prev->duration;
        pos = prev;
        if (acc >= m_fan_lead - 1e-6)
            break;
    }
    // With the dips gone, compare with the fan command now in effect at the new place.
    for (LineIt it = pos; it != m_lines.begin();) {
        -- it;
        if (it->kind == Kind::Barrier)
            break;
        if (it->kind == Kind::Fan) {
            if (std::abs(it->fan - cmd->fan) < 0.5) {
                // Same speed already: the command is redundant.
                m_lines.erase(cmd);
                return;
            }
            if (it->fan > cmd->fan)
                // Not an increase any more (it followed a dip that was dropped): leave it where it was.
                return;
            break;
        }
    }
    if (pos == cmd)
        return;
    Line line = std::move(*cmd);
    m_lines.erase(cmd);
    line.t_start = pos->t_start;
    if (m_comments)
        line.text += " ; spin-up lead";
    LineIt inserted = m_lines.insert(pos, std::move(line));
    // Fan commands left with no printing time between them and this one never take effect (dynamic overhang
    // fan speeds produce many): drop them, keeping only the last one.
    while (inserted != m_lines.begin()) {
        LineIt prev = std::prev(inserted);
        if (prev->duration > 0. || prev->kind == Kind::Barrier || prev->kind == Kind::Temperature)
            break;
        if (prev->kind == Kind::Fan) {
            if (m_last_restore && prev == *m_last_restore)
                break;
            m_lines.erase(prev);
        } else {
            // Comments and other zero-time lines: look past them.
            inserted = prev;
        }
    }
}

std::string ThermalLookahead::make_temperature_command(int temperature) const
{
    std::string s = "M104 S" + std::to_string(temperature);
    if (m_comments)
        s += " ; bridge temperature";
    return s;
}

void ThermalLookahead::end_bridge_section(LineIt section_end)
{
    m_in_bridge = false;
    const int drop = m_extruder < m_temp_drop.size() ? m_temp_drop[m_extruder] : (m_temp_drop.empty() ? 0 : m_temp_drop.front());
    if (drop <= 0 || m_bridge_time < m_temp_min_time)
        return;
    const int base = m_extruder < m_target.size() ? m_target[m_extruder] : 0;
    if (base <= 0)
        return;
    const int low = std::max(0, base - drop);

    const double end_time = section_end == m_lines.end() ? m_time : section_end->t_start;
    if (m_last_restore && m_bridge_start_time - m_last_restore_time < m_temp_lead && m_last_restore_temp == base) {
        // The previous bridge section ended a moment ago: stay at the lower temperature in between.
        LineIt previous_restore = *m_last_restore;
        m_last_restore.reset();
        m_lines.erase(previous_restore);
    } else {
        LineIt pos = lead_position(m_bridge_start, m_temp_lead, Kind::Temperature);
        m_lines.insert(pos, { make_temperature_command(low), pos->t_start, 0., Kind::Temperature });
    }
    LineIt restore = m_lines.insert(section_end, { make_temperature_command(base), end_time, 0., Kind::Temperature });
    m_last_restore      = restore;
    m_last_restore_time = end_time;
    m_last_restore_temp = base;
}

} // namespace Slic3r
