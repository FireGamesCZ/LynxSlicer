#include "I18N.hpp"
#include <wx/string.h>
#include <string>
#include <wx/translation.h>
#include <wx/strconv.h>
#include <cwchar>
#include <cwctype>

#include "libslic3r_version.h"

namespace Slic3r { namespace GUI { 

namespace {
// Part of a word, a file name or a URL: "OrcaSlicer/OrcaSlicer", ".orca_bundle", "OrcaCloud".
bool joined(wchar_t c) { return std::iswalnum(c) || c == L'/' || c == L'.' || c == L'_' || c == L'-'; }
}

// Upstream's strings name the application "OrcaSlicer", "Orca Slicer" or just "Orca". Show this fork's name
// instead, after translation, so neither the source strings nor the catalogs differ from upstream's.
// A bare "Orca" followed by a capitalised word names an upstream service or asset (Orca Cloud, Orca Cube,
// Orca Preset Bundle) and stays.
wxString I18N::rebrand(const wxString &s)
{
    if (s.Find("Orca") == wxNOT_FOUND)
        return s;
    const std::wstring in = s.ToStdWstring(), name = wxString(SLIC3R_APP_NAME).ToStdWstring();
    std::wstring out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size();) {
        auto at = [&](const wchar_t *w) { return in.compare(i, std::wcslen(w), w) == 0; };
        auto next = [&](size_t len) { return i + len < in.size() ? in[i + len] : L'\0'; };
        // A full stop ends a sentence unless a file extension or a host name goes on after it.
        auto ends = [&](size_t len) { return next(len) == L'.' ? !std::iswalnum(next(len + 1)) : !joined(next(len)); };
        const bool word_start = i == 0 || !joined(in[i - 1]);
        size_t len = 0;
        if (word_start && at(L"OrcaSlicer") && ends(10))
            len = 10;
        else if (word_start && at(L"Orca Slicer") && ends(11))
            len = 11;
        else if (word_start && at(L"Orca") && ends(4) && !(next(4) == L' ' && std::iswupper(next(5))))
            len = 4;
        if (len) {
            out += name;
            i += len;
        } else
            out += in[i++];
    }
    return wxString(out);
}

wxString L_str(const std::string &str)
{
	//! Explicitly specify that the source string is already in UTF-8 encoding
	return I18N::rebrand(wxGetTranslation(wxString(str.c_str(), wxConvUTF8)));
}

} }
