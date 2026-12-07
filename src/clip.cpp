// The Windows clipboard as UTF-8 text (clip.h).

#include "clip.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstring>

namespace
{
	bool Open()
	{
		// another program may hold it for a moment
		for (int i = 0; i < 5; ++i) {
			if (OpenClipboard(nullptr)) return true;
			Sleep(10);
		}
		return false;
	}
}

namespace Clip
{
	bool Set(const std::string& a_utf8)
	{
		// the text with Windows line ends
		std::string text;
		for (const char c : a_utf8) {
			if (c == '\n') text += '\r';
			text += c;
		}
		const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
		if (n < 0 || !Open()) return false;
		bool    ok = false;
		HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (std::size_t(n) + 1) * sizeof(wchar_t));
		if (mem) {
			if (auto* w = static_cast<wchar_t*>(GlobalLock(mem))) {
				if (n) MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), w, n);
				w[n] = L'\0';
				GlobalUnlock(mem);
				EmptyClipboard();
				ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
			}
			if (!ok) GlobalFree(mem);  // owned by the clipboard once set
		}
		CloseClipboard();
		return ok;
	}

	std::string Get()
	{
		if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !Open()) return {};
		std::string out;
		if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
			if (const auto* w = static_cast<const wchar_t*>(GlobalLock(h))) {
				const std::size_t cap = GlobalSize(h) / sizeof(wchar_t);
				const int         len = int(wcsnlen(w, cap));
				const int         n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
				if (n > 0) {
					out.resize(std::size_t(n));
					WideCharToMultiByte(CP_UTF8, 0, w, len, out.data(), n, nullptr, nullptr);
				}
				GlobalUnlock(h);
			}
		}
		CloseClipboard();
		return out;
	}
}
