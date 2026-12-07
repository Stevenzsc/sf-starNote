#pragma once

#include <cstddef>
#include <string>

// The Windows clipboard (Ctrl+C / X / V in the editor): plain text (CF_UNICODETEXT) and StarNote's own rich text
// (a private format, the journal's markup as UTF-8). Nothing else is read: pictures, files, HTML or RTF alone give no
// text. Kept apart from main.cpp: this file uses <Windows.h>, not CommonLibSF.
namespace Clip
{
	// plain text for other programs, a_rich (may be "") for StarNote; false if the clipboard is busy
	bool Set(const std::string& a_plain, const std::string& a_rich);

	struct Content
	{
		std::string text;            // the plain text, UTF-8
		std::string rich;            // StarNote markup when the copy came from StarNote, else ""
		bool        hasText = false;  // the clipboard has text at all
		bool        tooBig = false;   // more than a_maxBytes: not read
	};
	Content Get(std::size_t a_maxBytes);
}
