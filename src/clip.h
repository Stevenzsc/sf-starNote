#pragma once

#include <string>

// The Windows clipboard as UTF-8 text (Ctrl+C / X / V in the editor). Kept apart from main.cpp: this file uses
// <Windows.h>, not CommonLibSF.
namespace Clip
{
	bool        Set(const std::string& a_utf8);  // false if the clipboard is busy
	std::string Get();                           // "" if it has no text
}
