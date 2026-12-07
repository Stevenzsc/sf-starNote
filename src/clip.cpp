// The Windows clipboard: plain text and StarNote's own rich text (clip.h).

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

	UINT RichFormat()
	{
		static const UINT f = RegisterClipboardFormatW(L"StarNote.RichText");
		return f;
	}

	HGLOBAL Copy(const void* a_data, std::size_t a_bytes)
	{
		HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, a_bytes);
		if (!mem) return nullptr;
		void* p = GlobalLock(mem);
		if (!p) {
			GlobalFree(mem);
			return nullptr;
		}
		std::memcpy(p, a_data, a_bytes);
		GlobalUnlock(mem);
		return mem;
	}
}

namespace Clip
{
	bool Set(const std::string& a_plain, const std::string& a_rich)
	{
		// the text with Windows line ends, as UTF-16
		std::string text;
		for (const char c : a_plain) {
			if (c == '\n') text += '\r';
			text += c;
		}
		const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
		if (n < 0) return false;
		std::wstring w(std::size_t(n), L'\0');
		if (n) MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), w.data(), n);
		if (!Open()) return false;
		bool ok = false;
		EmptyClipboard();
		if (HGLOBAL mem = Copy(w.c_str(), (w.size() + 1) * sizeof(wchar_t))) {
			ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
			if (!ok) GlobalFree(mem);  // owned by the clipboard once set
		}
		if (ok && !a_rich.empty() && RichFormat()) {
			if (HGLOBAL mem = Copy(a_rich.c_str(), a_rich.size() + 1)) {
				if (!SetClipboardData(RichFormat(), mem)) GlobalFree(mem);
			}
		}
		CloseClipboard();
		return ok;
	}

	Content Get(std::size_t a_maxBytes)
	{
		Content out;
		if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !Open()) return out;
		if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
			out.hasText = true;
			const std::size_t size = GlobalSize(h);
			if (size / sizeof(wchar_t) * 3 > a_maxBytes) {  // up to 3 UTF-8 bytes a UTF-16 unit
				out.tooBig = true;
			} else if (const auto* w = static_cast<const wchar_t*>(GlobalLock(h))) {
				const int len = int(wcsnlen(w, size / sizeof(wchar_t)));
				const int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
				if (n > 0) {
					out.text.resize(std::size_t(n));
					WideCharToMultiByte(CP_UTF8, 0, w, len, out.text.data(), n, nullptr, nullptr);
				}
				GlobalUnlock(h);
			}
		}
		if (!out.tooBig && RichFormat() && IsClipboardFormatAvailable(RichFormat())) {
			if (HANDLE h = GetClipboardData(RichFormat())) {
				const std::size_t size = GlobalSize(h);
				if (size <= a_maxBytes * 2) {
					if (const auto* p = static_cast<const char*>(GlobalLock(h))) {
						out.rich.assign(p, strnlen(p, size));
						GlobalUnlock(h);
					}
				}
			}
		}
		CloseClipboard();
		return out;
	}
}
