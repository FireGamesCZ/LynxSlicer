///|/ Copyright (c) Prusa Research 2022 Vojtěch Bubník @bubnikv
///|/
///|/ PrusaSlicer is released under the terms of the AGPLv3 or higher
///|/
#pragma once

#include <boost/regex.hpp>
#include <string>
#include <vector>

namespace Slic3r {

// Applies the rules of the "gcode_substitutions" setting to blocks of G-code. A rule is four strings: the text to find,
// its replacement, the flags and a note. Flags: 'r' regular expression, 'i' case insensitive, 'w' whole word, and
// for a regular expression 's': a dot matches a line break as well, ^ and $ match at the ends of the block only.
class GCodeFindReplace {
public:
    // Throws RuntimeError with a translated message if the rules are not valid.
    explicit GCodeFindReplace(const std::vector<std::string> &gcode_substitutions);

    // Throws RuntimeError with a translated message if a regular expression is too complex for the text.
    std::string process_layer(const std::string &gcode) const;

private:
    struct Substitution {
        // Number of the rule in the setting, from 1.
        size_t          index { 0 };
        std::string     plain_pattern;
        boost::regex    regexp_pattern;
        std::string     format;

        bool            regexp { false };
        bool            case_insensitive { false };
        bool            whole_word { false };
        // Valid for regexp only. Perl's /s modifier without /m.
        bool            single_line { false };
    };
    std::vector<Substitution> m_substitutions;
};

}
