// StarNote (星记): a journal app for StarPhone Pro Max, in the spirit of Day One.
//
// Every entry keeps when it was written (real time and game time) and where (system, planet, place, coordinates,
// altitude), the planet's weather, the track the phone's Music app was playing, an activity, tags, photos and a
// rich text body typed with the real keyboard and IME (StarPhoneAPI TextCapture).
//
// Pages: home (tabs: timeline / calendar / places / tags), a filtered list, an entry, the editor (body or one line),
// entry details (activity, tags, photos, refresh the metadata), search.
// Storage: StoreSet per character: "ids" (JSON array, newest first) and "e:<id>" (one entry as JSON).

#include "SFSE/SFSE.h"

#include "StarPhoneAPI.h"
#include "clip.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <vector>

using json = nlohmann::json;

namespace
{
	const StarPhoneAPI* g_api = nullptr;
	int32_t             g_app = -1;

	bool HasCapture() { return g_api && g_api->size >= offsetof(StarPhoneAPI, TextCapture) + sizeof(void*); }
	bool HasFetch() { return g_api && g_api->size >= offsetof(StarPhoneAPI, Fetch) + sizeof(void*); }

	// ---- languages ----
	// Chinese and English are built in. Any other UI language is a translation file other modders can ship:
	// Data\SFSE\Plugins\StarNote\lang\<code>.tsv, <code> = the phone's LanguageCode() ("ru", "ja", "de", ...).
	// One string a line: <Chinese source> TAB <translation> TAB <English, for reference>. '#' starts a comment;
	// \n, \t and \\ are escapes; an empty or missing translation shows the English. Calendar keys: "@date"
	// ({y} {m} {d}), "@monthtitle" ({y} {month}), "@month1".."@month12". The template with every string is
	// lang\TRANSLATE_starnote.txt (made by tools/lang_strings.py).
	std::map<std::string, std::string> g_tr;      // Chinese source -> translation, for g_trCode
	std::string                        g_trCode;  // the language g_tr holds ("" none)

	bool Chinese() { return !g_api || g_api->Language() == 1; }

	std::string LangCode()
	{
		const char* c = g_api && g_api->LanguageCode ? g_api->LanguageCode() : nullptr;
		return c ? c : (Chinese() ? "zhhans" : "en");
	}

	std::string Unescape(const std::string& a_s)
	{
		std::string out;
		for (std::size_t i = 0; i < a_s.size(); ++i) {
			if (a_s[i] == '\\' && i + 1 < a_s.size()) {
				const char c = a_s[++i];
				out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
			} else {
				out += a_s[i];
			}
		}
		return out;
	}

	// the translation file of the phone's language now (again only when the language changed)
	void LoadLang()
	{
		const std::string code = LangCode();
		if (code == g_trCode) return;
		g_trCode = code;
		g_tr.clear();
		if (Chinese() || code == "en" || code.empty() || code.find_first_of("/\\.:") != std::string::npos) return;
		std::ifstream in(std::filesystem::path("Data/SFSE/Plugins/StarNote/lang") / (code + ".tsv"), std::ios::binary);
		if (!in) return;
		std::string line;
		int         lineNo = 0;
		while (std::getline(in, line)) {
			if (lineNo++ == 0 && line.rfind("\xEF\xBB\xBF", 0) == 0) line.erase(0, 3);  // a UTF-8 BOM
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (line.empty() || line[0] == '#') continue;
			const auto t1 = line.find('\t');
			if (t1 == std::string::npos) continue;
			const auto        t2 = line.find('\t', t1 + 1);
			const std::string tr = Unescape(line.substr(t1 + 1, t2 == std::string::npos ? std::string::npos : t2 - t1 - 1));
			if (!tr.empty()) g_tr[Unescape(line.substr(0, t1))] = tr;
		}
		REX::INFO("StarNote: {} translated strings for '{}'", g_tr.size(), code);
	}

	const std::string* Translated(const char* a_zh)
	{
		if (g_tr.empty()) return nullptr;
		const auto it = g_tr.find(a_zh);
		return it != g_tr.end() ? &it->second : nullptr;
	}

	// text in every UI language: the phone shows the player's, else English
	json T(const char* a_zh, const char* a_en)
	{
		json j{ { "zh", a_zh }, { "en", a_en } };
		if (const auto* tr = Translated(a_zh)) j[g_trCode] = *tr;
		return j;
	}
	std::string L(const char* a_zh, const char* a_en)
	{
		if (Chinese()) return a_zh;
		const auto* tr = Translated(a_zh);
		return tr ? *tr : a_en;
	}

	// the tile's name: built-in Russian and Japanese, or the translation of "星记"
	void NameTile()
	{
		if (!g_api || g_app < 0 || g_api->size < offsetof(StarPhoneAPI, SetName) + sizeof(void*)) return;
		static bool once = false;
		if (!once) {
			once = true;
			g_api->SetName(g_app, "ru", "Дневник");
			g_api->SetName(g_app, "ja", "星記");
		}
		if (const auto* tr = Translated("星记")) g_api->SetName(g_app, g_trCode.c_str(), tr->c_str());
	}

	// a calendar pattern from the translation ("" when there is none): {y} {m} {d} {month} filled in
	std::string CalPattern(const char* a_key, int a_y, int a_m, int a_d, const std::string& a_month = {})
	{
		const auto* p = Chinese() ? nullptr : Translated(a_key);
		if (!p) return {};
		std::string out = *p;
		auto        put = [&](const char* a_tag, const std::string& a_v) {
            for (auto at = out.find(a_tag); at != std::string::npos; at = out.find(a_tag, at + a_v.size())) out.replace(at, std::strlen(a_tag), a_v);
		};
		put("{y}", std::to_string(a_y));
		put("{m}", std::to_string(a_m));
		put("{d}", std::to_string(a_d));
		put("{month}", a_month);
		return out;
	}

	std::string Query(const char* a_key)
	{
		char       buf[512];
		const auto n = g_api->Query(a_key, buf, sizeof(buf));
		return n < 0 ? std::string{} : std::string(buf);
	}

	// ---- UTF-8 ----
	bool        Cont(unsigned char a_c) { return (a_c & 0xC0) == 0x80; }
	std::size_t PrevChar(const std::string& a_s, std::size_t a_i)
	{
		if (a_i == 0) return 0;
		--a_i;
		while (a_i > 0 && Cont(static_cast<unsigned char>(a_s[a_i]))) --a_i;
		return a_i;
	}
	std::size_t NextChar(const std::string& a_s, std::size_t a_i)
	{
		if (a_i >= a_s.size()) return a_s.size();
		++a_i;
		while (a_i < a_s.size() && Cont(static_cast<unsigned char>(a_s[a_i]))) ++a_i;
		return a_i;
	}
	int Chars(const std::string& a_s, std::size_t a_from, std::size_t a_to)
	{
		int n = 0;
		for (std::size_t i = a_from; i < a_to && i < a_s.size(); ++i) {
			if (!Cont(static_cast<unsigned char>(a_s[i]))) ++n;
		}
		return n;
	}
	std::size_t Advance(const std::string& a_s, std::size_t a_i, int a_chars, std::size_t a_limit)
	{
		while (a_chars-- > 0 && a_i < a_limit) a_i = NextChar(a_s, a_i);
		return std::min(a_i, a_limit);
	}
	std::string Cut(const std::string& a_s, int a_chars)
	{
		const std::size_t end = Advance(a_s, 0, a_chars, a_s.size());
		return end < a_s.size() ? a_s.substr(0, end) + "…" : a_s;
	}

	// markup removed (titles, previews, search)
	std::string Plain(const std::string& a_s)
	{
		std::string out;
		for (std::size_t i = 0; i < a_s.size();) {
			if (a_s[i] == '\\' && i + 1 < a_s.size()) {
				const std::size_t n = NextChar(a_s, i + 1);
				out += a_s.substr(i + 1, n - i - 1);
				i = n;
				continue;
			}
			if (a_s.compare(i, 2, "**") == 0 || a_s.compare(i, 2, "__") == 0 || a_s.compare(i, 2, "~~") == 0 || a_s.compare(i, 2, "==") == 0) {
				i += 2;
				continue;
			}
			out += a_s[i++];
		}
		return out;
	}
	std::string StripLinePrefix(std::string a_line)
	{
		for (const char* p : { "## ", "# ", "- ", "> ", "[ ] ", "[x] ", "[X] " }) {
			if (a_line.rfind(p, 0) == 0) return a_line.substr(std::char_traits<char>::length(p));
		}
		return a_line;
	}
	// markup characters a typed tag / one-line value must not start
	std::string Escape(const std::string& a_s)
	{
		std::string out;
		for (const char c : a_s) {
			if (c == '*' || c == '_' || c == '~' || c == '=' || c == '{' || c == '\\') out += '\\';
			out += c;
		}
		return out;
	}

	// ---- time ----
	std::int64_t NowMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	}
	std::tm Local(std::int64_t a_ms)
	{
		const std::time_t t = std::time_t(a_ms / 1000);
		std::tm           tm{};
		localtime_s(&tm, &t);
		return tm;
	}
	std::string Weekday(int a_wd)
	{
		static const char* zh[] = { "周日", "周一", "周二", "周三", "周四", "周五", "周六" };
		static const char* en[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
		return L(zh[a_wd % 7], en[a_wd % 7]);
	}
	std::string DateText(int a_y, int a_m, int a_d)  // "2330年1月1日 " / "2330-01-01 " / the translation's "@date"
	{
		if (auto p = CalPattern("@date", a_y, a_m, a_d); !p.empty()) return p + " ";
		char buf[48];
		if (Chinese()) std::snprintf(buf, sizeof(buf), "%d年%d月%d日 ", a_y, a_m, a_d);
		else std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d ", a_y, a_m, a_d);
		return buf;
	}
	std::string RealTime(std::int64_t a_ms, bool a_withTime = true)
	{
		const auto tm = Local(a_ms);
		char       buf[64];
		std::string s = DateText(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday) + Weekday(tm.tm_wday);
		if (a_withTime) {
			std::snprintf(buf, sizeof(buf), " %02d:%02d", tm.tm_hour, tm.tm_min);
			s += buf;
		}
		return s;
	}
	std::string DayKey(std::int64_t a_ms)  // "2026-12-07"
	{
		const auto tm = Local(a_ms);
		char       buf[16];
		std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
		return buf;
	}
	std::string MonthTitle(const std::string& a_key)
	{
		const int y = std::atoi(a_key.c_str()), m = std::atoi(a_key.c_str() + 5);
		static const char* en[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
		const int mi = std::clamp(m, 1, 12);
		if (!Chinese()) {
			const auto* name = Translated(("@month" + std::to_string(mi)).c_str());
			if (auto p = CalPattern("@monthtitle", y, m, 1, name ? *name : en[mi - 1]); !p.empty()) return p;
			if (name) return *name + " " + std::to_string(y);
		}
		char buf[48];
		if (Chinese()) std::snprintf(buf, sizeof(buf), "%d年%d月", y, m);
		else std::snprintf(buf, sizeof(buf), "%s %d", en[mi - 1], y);
		return buf;
	}

	// ---- activities (Day One's activity, Starfield's verbs) ----
	struct Activity
	{
		const char* key;
		const char* zh;
		const char* en;
		const char* icon;
	};
	constexpr Activity kActivities[] = {
		{ "explore", "探索", "Exploring", "E909" },   { "combat", "战斗", "Combat", "E7C1" },        { "trade", "交易", "Trading", "E719" },
		{ "pilot", "驾驶飞船", "Piloting", "E709" },   { "quest", "任务", "Questing", "E7C3" },      { "outpost", "建造前哨", "Outpost building", "E80F" },
		{ "research", "研究", "Research", "E9D2" },   { "mining", "采矿", "Mining", "E7EF" },        { "social", "社交", "Socializing", "E716" },
		{ "rest", "休息", "Resting", "E708" },        { "stealth", "潜行", "Sneaking", "E7B3" },
	};
	std::string ActivityName(const std::string& a_a)
	{
		for (const auto& a : kActivities) {
			if (a_a == a.key) return L(a.zh, a.en);
		}
		return a_a;  // the player's own words
	}

	// ---- entries ----
	struct Entry
	{
		std::string              id;
		std::int64_t             created = 0, edited = 0;  // real time, ms
		std::string              body;                     // rich text markup
		std::string              gameDate;                 // as the phone shows it
		std::string              gameYmd, gameTime;        // the in-game calendar: "2330-01-01", "14:30" ("" older entries)
		double                   gameHours = -1;
		std::string              system, planet, place, locationId;
		bool                     gps = false;
		double                   lat = 0, lon = 0;
		std::string              altitude, temperature, pressure, gravity;  // "" unknown
		std::string              music;
		std::string              activity, quest;
		std::vector<std::string> tags, photos;
		bool                     starred = false;

		std::string Title() const
		{
			std::size_t start = 0;
			while (start <= body.size()) {
				std::size_t end = body.find('\n', start);
				if (end == std::string::npos) end = body.size();
				auto line = Plain(StripLinePrefix(body.substr(start, end - start)));
				while (!line.empty() && line.back() == ' ') line.pop_back();
				if (!line.empty()) return Cut(line, 28);
				start = end + 1;
			}
			return L("无标题", "Untitled");
		}
		std::string Preview() const  // the text after the title line
		{
			const auto nl = body.find('\n');
			if (nl == std::string::npos) return {};
			std::string rest;
			for (char c : Plain(body.substr(nl + 1))) rest += c == '\n' ? ' ' : c;
			return Cut(rest, 40);
		}
		std::string Where() const
		{
			if (!place.empty() && !planet.empty() && place != planet) return place + " · " + planet;
			if (!place.empty()) return place;
			if (!planet.empty()) return planet;
			return system;
		}
	};

	json ToJson(const Entry& e)
	{
		json j{ { "id", e.id }, { "created", e.created }, { "edited", e.edited }, { "body", e.body }, { "game_date", e.gameDate },
			{ "game_ymd", e.gameYmd }, { "game_time", e.gameTime },
			{ "game_hours", e.gameHours }, { "system", e.system }, { "planet", e.planet }, { "place", e.place },
			{ "location_id", e.locationId }, { "gps", e.gps }, { "altitude", e.altitude }, { "temperature", e.temperature },
			{ "pressure", e.pressure }, { "gravity", e.gravity }, { "music", e.music }, { "activity", e.activity }, { "quest", e.quest },
			{ "tags", e.tags }, { "photos", e.photos }, { "starred", e.starred } };
		if (e.gps) j["lat"] = e.lat, j["lon"] = e.lon;
		return j;
	}
	Entry FromJson(const json& j)
	{
		Entry e;
		auto  s = [&](const char* k) { return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string{}; };
		e.id = s("id");
		e.created = j.value("created", std::int64_t(0));
		e.edited = j.value("edited", e.created);
		e.body = s("body");
		e.gameDate = s("game_date");
		e.gameYmd = s("game_ymd"), e.gameTime = s("game_time");
		e.gameHours = j.value("game_hours", -1.0);
		e.system = s("system"), e.planet = s("planet"), e.place = s("place"), e.locationId = s("location_id");
		e.gps = j.value("gps", false);
		e.lat = j.value("lat", 0.0), e.lon = j.value("lon", 0.0);
		e.altitude = s("altitude"), e.temperature = s("temperature"), e.pressure = s("pressure"), e.gravity = s("gravity");
		e.music = s("music"), e.activity = s("activity"), e.quest = s("quest");
		if (j.contains("tags") && j["tags"].is_array()) {
			for (const auto& t : j["tags"]) if (t.is_string()) e.tags.push_back(t.get<std::string>());
		}
		if (j.contains("photos") && j["photos"].is_array()) {
			for (const auto& t : j["photos"]) if (t.is_string()) e.photos.push_back(t.get<std::string>());
		}
		e.starred = j.value("starred", false);
		return e;
	}

	std::vector<Entry> g_entries;  // newest first
	bool               g_loaded = false;  // a character's journal is loaded

	bool StoreGet(const std::string& a_key, std::string& a_out)
	{
		std::vector<char> buf(4096);
		int32_t           n = g_api->StoreGet(g_app, STARPHONE_STORE_CHARACTER, a_key.c_str(), buf.data(), uint32_t(buf.size()));
		if (n < 0) return false;
		if (std::size_t(n) >= buf.size()) {
			buf.resize(std::size_t(n) + 1);
			n = g_api->StoreGet(g_app, STARPHONE_STORE_CHARACTER, a_key.c_str(), buf.data(), uint32_t(buf.size()));
			if (n < 0) return false;
		}
		a_out.assign(buf.data(), std::size_t(n));
		return true;
	}

	std::string g_loadedIds;  // the id list the entries in memory were loaded from

	// the app's settings (Settings > App settings > StarNote), for every character
	struct Prefs
	{
		bool realDates = false;  // dates in real time instead of the game's calendar
		bool autoMusic = true;   // a new entry keeps the music playing
		bool thumbs = true;      // lists show an entry's first photo
		bool hints = true;       // the editor shows its shortcut keys
		int  pageSize = 50;      // entries a list shows before "more"
	};
	Prefs g_prefs;
	constexpr int kPageSizes[] = { 30, 50, 100 };

	void LoadPrefs()
	{
		std::vector<char> buf(1024);
		if (g_api->StoreGet(g_app, STARPHONE_STORE_GLOBAL, "prefs", buf.data(), uint32_t(buf.size())) < 0) return;
		const json j = json::parse(buf.data(), nullptr, false);
		if (!j.is_object()) return;
		g_prefs.realDates = j.value("real_dates", g_prefs.realDates);
		g_prefs.autoMusic = j.value("auto_music", g_prefs.autoMusic);
		g_prefs.thumbs = j.value("thumbs", g_prefs.thumbs);
		g_prefs.hints = j.value("hints", g_prefs.hints);
		g_prefs.pageSize = std::clamp(j.value("page_size", g_prefs.pageSize), 10, 500);
	}
	void SavePrefs()
	{
		const json j{ { "real_dates", g_prefs.realDates }, { "auto_music", g_prefs.autoMusic }, { "thumbs", g_prefs.thumbs }, { "hints", g_prefs.hints },
			{ "page_size", g_prefs.pageSize } };
		g_api->StoreSet(g_app, STARPHONE_STORE_GLOBAL, "prefs", j.dump().c_str());
	}

	// the character's journal; every OPEN asks, but entries are read again only when the id list changed (another
	// character, another save): a journal of thousands of entries must not be parsed each time the app opens
	void Load()
	{
		std::string ids;
		const bool  have = StoreGet("ids", ids);
		if (have && g_loaded && ids == g_loadedIds) return;
		g_entries.clear();
		g_loaded = false;
		g_loadedIds.clear();
		// no character loaded: StoreSet fails too; a test write tells "empty journal" from "no character"
		if (!have) {
			if (g_api->StoreSet(g_app, STARPHONE_STORE_CHARACTER, "ids", "[]") != 0) return;
			ids = "[]";
		}
		g_loaded = true;
		g_loadedIds = ids;
		const json list = json::parse(ids, nullptr, false);
		if (!list.is_array()) return;
		for (const auto& id : list) {
			if (!id.is_string()) continue;
			std::string raw;
			if (!StoreGet("e:" + id.get<std::string>(), raw)) continue;
			const json j = json::parse(raw, nullptr, false);
			if (j.is_object()) g_entries.push_back(FromJson(j));
		}
		std::sort(g_entries.begin(), g_entries.end(), [](const Entry& a, const Entry& b) { return a.created > b.created; });
	}

	void SaveIds()
	{
		json ids = json::array();
		for (const auto& e : g_entries) ids.push_back(e.id);
		g_loadedIds = ids.dump();
		g_api->StoreSet(g_app, STARPHONE_STORE_CHARACTER, "ids", g_loadedIds.c_str());
	}
	void SaveEntry(const Entry& e)
	{
		g_api->StoreSet(g_app, STARPHONE_STORE_CHARACTER, ("e:" + e.id).c_str(), ToJson(e).dump().c_str());
	}

	Entry* Find(const std::string& a_id)
	{
		for (auto& e : g_entries) {
			if (e.id == a_id) return &e;
		}
		return nullptr;
	}

	// the game's state now: where, when, weather, music, a guessed activity
	void Capture(Entry& e)
	{
		e.gameDate = Query("date");
		e.gameYmd = Query("game_ymd"), e.gameTime = Query("game_time");
		e.gameHours = std::atof(Query("game_hours").c_str());
		e.system = Query("system"), e.planet = Query("planet"), e.place = Query("place");
		e.locationId = Query("location_id");
		e.gps = Query("gps") == "1";
		if (e.gps) e.lat = std::atof(Query("lat").c_str()), e.lon = std::atof(Query("lon").c_str());
		e.altitude = Query("altitude");
		e.temperature = Query("temperature"), e.pressure = Query("pressure"), e.gravity = Query("gravity");
		e.music = g_prefs.autoMusic && Query("music_playing") == "1" ? Query("music_title") : std::string{};
		if (e.activity.empty()) {
			if (Query("weapon_drawn") == "1") e.activity = "combat";
			else if (Query("sneaking") == "1") e.activity = "stealth";
			else if (e.planet.empty()) e.activity = "pilot";
			else e.activity = "explore";
		}
		if (HasFetch()) g_api->Fetch(g_app, "quests", ("quest:" + e.id).c_str());  // the tracked quest, answered later
	}

	// ---- navigation state ----
	enum class Page
	{
		kHome,
		kList,      // filtered list (day / month / place / tag / search / starred / on this day)
		kEntry,
		kEditor,
		kDetails,
		kActivity,
		kTags,
		kPhotos,
		kDelete,
		kSettings,  // Settings > App settings
	};
	Page        g_page = Page::kHome;
	int         g_tab = 0;  // home: 0 timeline, 1 calendar, 2 places, 3 activities, 4 tags
	int         g_limit = 0;  // entries a list shows (0: the page size); "more" adds a page
	std::string g_entry;    // open entry id
	Page        g_entryBack = Page::kHome;  // where Back on an entry goes (home or a list)
	bool        g_detailsFromEditor = false;  // details opened while writing (Ctrl+E): Back goes on writing
	std::size_t g_bodyCaret = std::string::npos;  // where the body's caret was when writing paused for details
	std::string g_filterKind, g_filterValue;
	std::string g_anim;  // next page's slide
	json        g_photoList = json::array();  // last Fetch "photos"
	json        g_questList = json::array();  // last Fetch "quests"
	bool        g_waitShot = false;  // went to the camera (photo picker, Ctrl+P): the new photo joins the entry
	std::string g_newestBefore;      // the newest photo when it went
	int         g_shotPolls = 0;     // photo list fetches since coming back (gives up after a while)

	// ---- editor ----
	struct Editor
	{
		std::string              field;  // "body", "tag", "activity", "place", "music", "quest", "search"
		std::string              text;
		std::size_t              caret = 0;  // byte offset
		std::string              comp;       // IME composition
		std::vector<std::string> cand;
		int                      candSel = -1;
		bool                     typing = false;  // capture is on
		bool                     line = false;    // one line: Enter finishes
		Page                     back = Page::kEntry;
		bool                     dirty = false;
		std::size_t              anchor = std::string::npos;  // the selection's other end (Shift + moves); npos: none
		std::string              notice;                      // a one-time line under the text (paste refused, limit)
	};
	Editor g_ed;

	// Length limits, in characters as shown (markup not counted). An entry of 2 000: a full journal page; its JSON
	// (at most 3 bytes a CJK character, plus styles) stays well inside StarPhone's 64 KB per saved value, and the
	// phone lays the whole text out again on every key without a hitch. One-line fields (tag, place, ...): 40.
	constexpr int         kMaxBodyChars = 2000;
	constexpr int         kMaxLineChars = 40;
	constexpr std::size_t kMaxClipBytes = 256 * 1024;  // a bigger clipboard is not even read

	int ShownChars(const std::string& a_s)
	{
		const auto p = Plain(a_s);
		return Chars(p, 0, p.size());
	}
	int MaxChars() { return g_ed.line ? kMaxLineChars : kMaxBodyChars; }

	// text the phone can draw: no control characters (line breaks stay), no invisible format characters, nothing
	// outside the Basic Multilingual Plane (emoji: the phone's fonts have none); a_dropped is set when any went
	std::string CleanText(const std::string& a_s, bool& a_dropped)
	{
		std::string out;
		for (std::size_t i = 0; i < a_s.size();) {
			const auto  c0 = static_cast<unsigned char>(a_s[i]);
			const int   len = c0 < 0x80 ? 1 : (c0 >> 5) == 6 ? 2 : (c0 >> 4) == 14 ? 3 : (c0 >> 3) == 30 ? 4 : 0;
			std::uint32_t cp = 0;
			bool        ok = len > 0 && i + std::size_t(len) <= a_s.size();
			if (ok) {
				cp = len == 1 ? c0 : len == 2 ? (c0 & 0x1F) : len == 3 ? (c0 & 0x0F) : (c0 & 0x07);
				for (int k = 1; k < len; ++k) {
					const auto cc = static_cast<unsigned char>(a_s[i + std::size_t(k)]);
					if ((cc & 0xC0) != 0x80) ok = false;
					cp = (cp << 6) | (cc & 0x3F);
				}
			}
			const std::size_t step = ok ? std::size_t(len) : 1;
			if (ok && cp == '\r') {  // Windows line ends: the \n stays
				i += step;
				continue;
			}
			const bool keep = ok && (cp == '\n' || (cp >= 0x20 && cp != 0x7F && !(cp >= 0x80 && cp <= 0x9F) && !(cp >= 0x200B && cp <= 0x200F) &&
			                                        !(cp >= 0x2028 && cp <= 0x202E) && !(cp >= 0x2060 && cp <= 0x206F) && !(cp >= 0xD800 && cp <= 0xDFFF) &&
			                                        !(cp >= 0xFE00 && cp <= 0xFE0F) && cp != 0xFEFF && cp < 0xFFF0));
			if (keep) out.append(a_s, i, step);
			else a_dropped = true;
			i += step;
		}
		return out;
	}

	// the selection: anchor .. caret, either way round
	bool        HasSel() { return g_ed.anchor != std::string::npos && g_ed.anchor != g_ed.caret && g_ed.anchor <= g_ed.text.size(); }
	std::size_t SelStart() { return std::min(g_ed.anchor, g_ed.caret); }
	std::size_t SelEnd() { return std::max(g_ed.anchor, g_ed.caret); }

	// a position right after an escaping backslash ("\*"): nothing may stand between the two
	bool AfterEscape(std::size_t a_p)
	{
		const auto& t = g_ed.text;
		for (std::size_t i = 0; i < a_p && i < t.size();) {
			if (t[i] == '\\') {
				if (i + 1 == a_p) return true;
				i = NextChar(t, i + 1);
			} else {
				i = NextChar(t, i);
			}
		}
		return false;
	}
	std::size_t Bound(std::size_t a_p)  // a selection end or caret that keeps an escape whole
	{
		a_p = std::min(a_p, g_ed.text.size());
		return AfterEscape(a_p) ? a_p - 1 : a_p;
	}

	void Show();

	void Go(Page a_page, const char* a_anim = "push")
	{
		g_page = a_page;
		g_anim = a_anim;
		Show();
	}

	// ---- pages ----
	json Link(json a_text, const std::string& a_to, json a_sub = nullptr, const char* a_icon = nullptr)
	{
		json b{ { "link", std::move(a_text) }, { "to", a_to } };
		if (!a_sub.is_null()) b["sub"] = std::move(a_sub);
		if (a_icon) b["icon"] = a_icon;
		return b;
	}

	// days: the in-game calendar first (the journal lives in 2330), real time for entries from before the phone told it
	std::string DayOf(const Entry& e) { return !g_prefs.realDates && e.gameYmd.size() == 10 ? e.gameYmd : DayKey(e.created); }  // "2330-01-01"
	std::string MonthOf(const Entry& e) { return DayOf(e).substr(0, 7); }
	std::string Today()
	{
		const auto g = g_prefs.realDates ? std::string{} : Query("game_ymd");
		return g.size() == 10 ? g : DayKey(NowMs());
	}
	std::int64_t DayIndex(const std::string& a_ymd)  // days since 1970 of "YYYY-MM-DD"
	{
		std::tm t{};
		t.tm_year = std::atoi(a_ymd.c_str()) - 1900;
		t.tm_mon = std::atoi(a_ymd.c_str() + 5) - 1;
		t.tm_mday = std::atoi(a_ymd.c_str() + 8);
		t.tm_hour = 12;
		return std::int64_t(_mkgmtime(&t) / 86400);
	}
	std::string DayName(const std::string& a_ymd)  // "2330年1月1日 周二"
	{
		if (a_ymd.size() < 10) return a_ymd;
		const int y = std::atoi(a_ymd.c_str()), m = std::atoi(a_ymd.c_str() + 5), d = std::atoi(a_ymd.c_str() + 8);
		const auto idx = DayIndex(a_ymd);
		return DateText(y, m, d) + Weekday(int(((idx % 7) + 11) % 7));  // 1970-01-01 was a Thursday
	}
	std::string GameWhen(const Entry& e)  // the in-game date and clock
	{
		if (e.gameYmd.size() == 10) return DayName(e.gameYmd) + (e.gameTime.empty() ? "" : " " + e.gameTime);
		return e.gameDate;
	}

	std::string EntrySub(const Entry& e)
	{
		std::string sub = DayName(DayOf(e));
		const auto  where = e.Where();
		if (!where.empty()) sub += " · " + where;
		if (!e.tags.empty()) {
			sub += " ·";
			for (const auto& t : e.tags) sub += " #" + t;
		}
		return sub;
	}

	// a music note from the phone's icon font (U+E8D6, Segoe Fluent Icons): text in the icon range is drawn with it;
	// U+266A has no glyph in the phone's text fonts (a box)
	const std::string kNoteGlyph = "\xEE\xA3\x96 ";

	constexpr std::size_t kMaxPhotos = 3;

	// an entry's photos side by side (one row of tiles: pictures only)
	void PhotoRow(json& a_blocks, const Entry& e)
	{
		const int cols = int(std::clamp<std::size_t>(e.photos.size(), 1, kMaxPhotos));
		for (std::size_t i = 0; i < e.photos.size(); ++i) {
			json t{ { "tile", e.photos[i] } };
			if (i == 0) t["cols"] = cols;
			a_blocks.push_back(t);
		}
	}

	json EntryLink(const Entry& e)
	{
		json b = Link((e.starred ? "★ " : "") + e.Title(), "open:" + e.id, EntrySub(e));
		if (g_prefs.thumbs && !e.photos.empty()) b["thumb"] = e.photos.front();
		else b["icon"] = "E70B";
		return b;
	}

	// entries grouped by month with headings, a page at a time: thousands of rows (and their thumbnails) would make
	// every page change slow
	void ListBlocks(json& a_blocks, const std::vector<const Entry*>& a_list)
	{
		const std::size_t limit = std::size_t(g_limit > 0 ? g_limit : g_prefs.pageSize);
		std::string       month;
		for (std::size_t i = 0; i < a_list.size() && i < limit; ++i) {
			const auto* e = a_list[i];
			const auto m = MonthOf(*e);
			if (m != month) {
				month = m;
				a_blocks.push_back({ { "h", MonthTitle(m) } });
			}
			a_blocks.push_back(EntryLink(*e));
		}
		if (a_list.size() > limit) {
			a_blocks.push_back(Link(T("载入更多", "Load more"), "more", json(L("还有 ", "") + std::to_string(a_list.size() - limit) + L(" 篇", " more")), "E74B"));
		}
	}

	int Streak()  // days in a row with an entry, ending today or yesterday
	{
		std::set<std::int64_t> days;
		for (const auto& e : g_entries) days.insert(DayIndex(DayOf(e)));
		std::int64_t d = DayIndex(Today());
		if (!days.count(d)) --d;
		int n = 0;
		while (days.count(d)) ++n, --d;
		return n;
	}

	json HomePage()
	{
		json blocks = json::array();
		blocks.push_back({ { "choice", { T("时间线", "Timeline"), T("日历", "Calendar"), T("地点", "Places"), T("活动", "Activities"), T("标签", "Tags") } }, { "to", "tab:{i}" },
			{ "selected", g_tab }, { "tabs", true } });
		if (!g_loaded) {
			blocks.push_back({ { "p", T("载入存档后才能写日记：日记跟着角色走。", "Load a save first: the journal belongs to a character.") } });
			return { { "id", "home" }, { "title", T("星记", "StarNote") }, { "blocks", blocks } };
		}
		if (g_tab == 0) {
			blocks.push_back(Link(T("写新日记", "New entry"), "new", T("记下此刻的地点、时间、天气和音乐", "Saves where, when, the weather and the music"), "E710"));
			blocks.push_back(Link(T("搜索", "Search"), "search", nullptr, "E721"));
			// on this day: the same calendar day in earlier years / months
			const auto today = Today();
			std::vector<const Entry*> otd;
			for (const auto& e : g_entries) {
				const auto d = DayOf(e);
				if (d.substr(8) == today.substr(8) && d != today) otd.push_back(&e);
			}
			if (!otd.empty()) blocks.push_back(Link(T("那年今日", "On this day"), "filter:otd:", json(std::to_string(otd.size()) + L(" 篇", " entries")), "E81C"));
			if (g_entries.empty()) {
				blocks.push_back({ { "note", T("还没有日记。写下第一篇吧。", "No entries yet. Write the first one.") } });
			} else {
				std::vector<const Entry*> all;
				for (const auto& e : g_entries) all.push_back(&e);
				ListBlocks(blocks, all);
			}
		} else if (g_tab == 1) {
			// the last 30 days as a chart, totals, then months
			std::map<std::int64_t, int> perDay;
			for (const auto& e : g_entries) ++perDay[DayIndex(DayOf(e))];
			const std::int64_t today = DayIndex(Today());
			json               series = json::array();
			for (std::int64_t d = today - 29; d <= today; ++d) series.push_back(perDay.count(d) ? perDay[d] : 0);
			blocks.push_back({ { "chart", series }, { "title", T("最近 30 天", "Last 30 days") } });
			int thisMonth = 0;
			for (const auto& e : g_entries) thisMonth += MonthOf(e) == Today().substr(0, 7);
			blocks.push_back({ { "kv", { T("日记", "Entries"), std::to_string(g_entries.size()) } } });
			blocks.push_back({ { "kv", { T("本月", "This month"), std::to_string(thisMonth) } } });
			blocks.push_back({ { "kv", { T("连续天数", "Day streak"), std::to_string(Streak()) } } });
			blocks.push_back({ { "kv", { T("写过的天数", "Days written"), std::to_string(perDay.size()) } } });
			int starred = 0;
			for (const auto& e : g_entries) starred += e.starred;
			if (starred) blocks.push_back(Link(T("收藏", "Starred"), "filter:star:", json(std::to_string(starred)), "E734"));
			std::map<std::string, std::map<std::string, int>, std::greater<>> months;  // month -> day -> count
			for (const auto& e : g_entries) ++months[MonthOf(e)][DayOf(e)];
			// a link per month (a few thousand entries make hundreds of days: the month's list has them)
			if (!months.empty()) blocks.push_back({ { "h", T("按月", "By month") } });
			for (const auto& [m, days] : months) {
				int n = 0;
				for (const auto& [_, k] : days) n += k;
				blocks.push_back(Link(MonthTitle(m), "filter:month:" + m,
					json(std::to_string(n) + L(" 篇 · ", " entries · ") + std::to_string(days.size()) + L(" 天", " days")), "E787"));
			}
		} else if (g_tab == 2) {
			// places: planets with their places (a map of entry points was dropped: its labels overlapped and it said little)
			std::map<std::string, std::map<std::string, int>> planets;
			for (const auto& e : g_entries) ++planets[e.planet.empty() ? (e.system.empty() ? L("太空", "Space") : e.system) : e.planet][e.place];
			for (const auto& [planet, places] : planets) {
				int total = 0;
				for (const auto& [_, n] : places) total += n;
				blocks.push_back(Link(planet, "filter:planet:" + planet, json(std::to_string(total) + L(" 篇", " entries")), "E909"));
				for (const auto& [place, n] : places) {
					if (place.empty() || place == planet) continue;
					blocks.push_back(Link("   " + place, "filter:place:" + place, json(std::to_string(n) + L(" 篇", " entries"))));
				}
			}
			if (planets.empty()) blocks.push_back({ { "note", T("还没有地点。", "No places yet.") } });
		} else if (g_tab == 3) {
			// activities: the built-in ones in their order, then the player's own, then entries without one
			std::map<std::string, int> acts;
			for (const auto& e : g_entries) ++acts[e.activity];
			auto count = [&](int a_n) { return json(std::to_string(a_n) + L(" 篇", " entries")); };
			for (const auto& a : kActivities) {
				if (const auto it = acts.find(a.key); it != acts.end()) blocks.push_back(Link(L(a.zh, a.en), std::string("filter:act:") + a.key, count(it->second), a.icon));
			}
			for (const auto& [a, n] : acts) {
				if (a.empty() || std::any_of(std::begin(kActivities), std::end(kActivities), [&](const Activity& x) { return a == x.key; })) continue;
				blocks.push_back(Link(a, "filter:act:" + a, count(n), "E70F"));
			}
			if (const auto it = acts.find(""); it != acts.end()) blocks.push_back(Link(T("未设置活动", "No activity"), "filter:act:", count(it->second), "E9CE"));
			if (g_entries.empty()) blocks.push_back({ { "note", T("还没有日记。", "No entries yet.") } });
		} else {
			std::map<std::string, int> tags;
			for (const auto& e : g_entries) {
				for (const auto& t : e.tags) ++tags[t];
			}
			for (const auto& [t, n] : tags) blocks.push_back(Link("#" + t, "filter:tag:" + t, json(std::to_string(n)), "E8EC"));
			if (tags.empty()) blocks.push_back({ { "note", T("还没有标签。在日记的“详情”里添加。", "No tags yet. Add them in an entry's details.") } });
		}
		return { { "id", "home" }, { "title", T("星记", "StarNote") }, { "blocks", blocks } };
	}

	bool Matches(const Entry& e)
	{
		const auto& k = g_filterKind;
		const auto& v = g_filterValue;
		if (k == "day") return DayOf(e) == v;
		if (k == "month") return MonthOf(e) == v;
		if (k == "planet") return e.planet == v || (e.planet.empty() && (e.system == v || v == L("太空", "Space")));
		if (k == "place") return e.place == v;
		if (k == "tag") return std::find(e.tags.begin(), e.tags.end(), v) != e.tags.end();
		if (k == "act") return e.activity == v;
		if (k == "star") return e.starred;
		if (k == "otd") {
			const auto d = DayOf(e), today = Today();
			return d.substr(8) == today.substr(8) && d != today;
		}
		if (k == "search") {
			if (v.empty()) return false;
			auto lower = [](std::string s) {
				for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
				return s;
			};
			const auto q = lower(v);
			std::string hay = Plain(e.body) + " " + e.Where() + " " + e.system + " " + e.music + " " + ActivityName(e.activity) + " " + e.quest;
			for (const auto& t : e.tags) hay += " #" + t;
			return lower(hay).find(q) != std::string::npos;
		}
		return false;
	}

	json ListPage()
	{
		std::string title;
		const auto& k = g_filterKind;
		if (k == "day") title = g_filterValue;
		else if (k == "tag") title = "#" + g_filterValue;
		else if (k == "act") title = g_filterValue.empty() ? L("未设置活动", "No activity") : ActivityName(g_filterValue);
		else if (k == "month") title = MonthTitle(g_filterValue);
		else if (k == "star") title = L("收藏", "Starred");
		else if (k == "otd") title = L("那年今日", "On this day");
		else if (k == "search") title = L("搜索：", "Search: ") + g_filterValue;
		else title = g_filterValue;
		json blocks = json::array();
		if (k == "search") blocks.push_back(Link(T("重新搜索", "Search again"), "search", nullptr, "E721"));
		std::vector<const Entry*> list;
		for (const auto& e : g_entries) {
			if (Matches(e)) list.push_back(&e);
		}
		if (list.empty()) blocks.push_back({ { "note", T("没有日记。", "No entries.") } });
		ListBlocks(blocks, list);
		return { { "id", "list:" + k + ":" + g_filterValue }, { "title", title }, { "back", "home" }, { "blocks", blocks } };
	}

	std::string Weather(const Entry& e)
	{
		std::string s;
		if (!e.temperature.empty()) s += e.temperature + " °C";
		// StarPhone 1.5.1 wrote "0.00" when the planet's pressure was not known (Akila): only real values are shown
		if (std::atof(e.pressure.c_str()) > 0.0) s += (s.empty() ? "" : " · ") + e.pressure + " atm";
		if (!e.gravity.empty()) s += (s.empty() ? "" : " · ") + e.gravity + " g";
		return s;
	}

	json EntryPage()
	{
		const Entry* e = Find(g_entry);
		if (!e) return HomePage();
		json blocks = json::array();
		PhotoRow(blocks, *e);
		blocks.push_back({ { "rich", e->body.empty() ? std::string("**") + L("（空白）", "(empty)") + "**" : e->body } });
		blocks.push_back({ { "hr", true } });
		auto kv = [&](json a_label, const std::string& a_value) {
			if (!a_value.empty()) blocks.push_back({ { "kv", { std::move(a_label), a_value } } });
		};
		if (g_prefs.realDates) kv(T("现实时间", "Real time"), RealTime(e->created));
		kv(T("游戏时间", "Game time"), GameWhen(*e));
		if (!g_prefs.realDates) kv(T("现实时间", "Real time"), RealTime(e->created));
		kv(T("地点", "Place"), e->Where());
		kv(T("星系", "System"), e->system);
		if (e->gps) {
			char buf[64];
			std::snprintf(buf, sizeof(buf), "%.4f°%c %.4f°%c", std::abs(e->lat), e->lat >= 0 ? 'N' : 'S', std::abs(e->lon), e->lon >= 0 ? 'E' : 'W');
			kv(T("坐标", "Coordinates"), buf);
		}
		if (!e->altitude.empty()) kv(T("海拔（地表相对）", "Altitude (local)"), e->altitude + " m");
		kv(T("天气", "Weather"), Weather(*e));
		kv(T("音乐", "Music"), e->music.empty() ? std::string{} : kNoteGlyph + e->music);
		kv(T("活动", "Activity"), ActivityName(e->activity));
		kv(T("任务", "Quest"), e->quest);
		if (!e->tags.empty()) {
			std::string t;
			for (const auto& x : e->tags) t += (t.empty() ? "#" : " #") + x;
			kv(T("标签", "Tags"), t);
		}
		if (e->edited > e->created + 60000) kv(T("最后编辑", "Edited"), RealTime(e->edited));
		blocks.push_back({ { "hr", true } });
		blocks.push_back(Link(T("编辑正文", "Edit text"), "edit", nullptr, "E70F"));
		blocks.push_back(Link(T("详情：活动、标签、照片", "Details: activity, tags, photos"), "details", nullptr, "E946"));
		blocks.push_back({ { "toggle", T("收藏", "Starred") }, { "to", "star:{on}" }, { "on", e->starred } });
		blocks.push_back(Link(T("删除这篇日记", "Delete this entry"), "delete", nullptr, "E74D"));
		return { { "id", "entry:" + e->id }, { "title", e->Title() }, { "back", "up" }, { "blocks", blocks } };
	}

	json DetailsPage()
	{
		const Entry* e = Find(g_entry);
		if (!e) return HomePage();
		json blocks = json::array();
		if (g_detailsFromEditor) blocks.push_back(Link(T("继续写", "Back to writing"), "entry", nullptr, "E70F"));
		blocks.push_back(Link(T("活动", "Activity"), "activity", json(e->activity.empty() ? L("未设置", "not set") : ActivityName(e->activity)), "E7C3"));
		blocks.push_back(Link(T("地点", "Place"), "ed-place", json(e->Where().empty() ? L("未设置", "not set") : e->Where()), "E707"));
		{
			const auto here = !Query("place").empty() ? Query("place") : !Query("planet").empty() ? Query("planet") : Query("system");
			blocks.push_back(Link(T("   用当前地点", "   Use where I am"), "place-now", json(here.empty() ? L("位置未知", "unknown") : here), "E81D"));
		}
		blocks.push_back(Link(T("音乐", "Music"), "ed-music", json(e->music.empty() ? L("无", "none") : e->music), "E8D6"));
		{
			const auto now = Query("music_playing") == "1" ? Query("music_title") : std::string{};
			blocks.push_back(Link(T("   用正在播放的", "   Use what is playing"), "music-now", json(now.empty() ? L("未在播放", "nothing playing") : kNoteGlyph + now), "E768"));
		}
		std::string tags;
		for (const auto& x : e->tags) tags += (tags.empty() ? "#" : " #") + x;
		blocks.push_back(Link(T("标签", "Tags"), "tags", json(tags.empty() ? L("无", "none") : tags), "E8EC"));
		blocks.push_back(Link(T("照片", "Photos"), "photos", json(std::to_string(e->photos.size()) + " / " + std::to_string(kMaxPhotos)), "E91B"));
		blocks.push_back(Link(T("用此刻的状态更新", "Update to now"), "recapture",
			T("地点、游戏时间、天气、海拔和音乐换成现在的", "Place, game time, weather, altitude and music from now"), "E72C"));
		if (!g_detailsFromEditor) blocks.push_back(Link(T("编辑正文", "Edit text"), "edit", nullptr, "E70F"));
		return { { "id", "details:" + e->id }, { "title", T("详情", "Details") }, { "back", "entry" }, { "blocks", blocks } };
	}

	json ActivityPage()
	{
		const Entry* e = Find(g_entry);
		if (!e) return HomePage();
		json blocks = json::array();
		for (const auto& a : kActivities) {
			json b = Link(T(a.zh, a.en), std::string("act:") + a.key, e->activity == a.key ? json(L("当前", "current")) : json(nullptr), a.icon);
			blocks.push_back(b);
		}
		blocks.push_back(Link(T("自己写…", "Your own…"), "act-custom", nullptr, "E70F"));
		// the tracked quests (Fetch "quests")
		bool any = false;
		for (const auto& q : g_questList) {
			if (!q.is_object() || !q.value("tracked", false)) continue;
			if (!any) blocks.push_back({ { "h", T("追踪中的任务", "Tracked quests") } }), any = true;
			const auto name = q.value("name", std::string{});
			blocks.push_back(Link(name, "quest:" + name, e->quest == name ? json(L("当前", "current")) : json(nullptr), "E7C3"));
		}
		if (!e->quest.empty()) blocks.push_back(Link(T("清除任务", "Clear quest"), "quest:", nullptr, "E711"));
		return { { "id", "activity:" + e->id }, { "title", T("活动", "Activity") }, { "back", "details" }, { "blocks", blocks } };
	}

	json TagsPage()
	{
		const Entry* e = Find(g_entry);
		if (!e) return HomePage();
		json                  blocks = json::array();
		std::set<std::string> all(e->tags.begin(), e->tags.end());
		for (const auto& x : g_entries) all.insert(x.tags.begin(), x.tags.end());
		blocks.push_back(Link(T("新标签…", "New tag…"), "tag-new", nullptr, "E710"));
		for (const auto& t : all) {
			const bool on = std::find(e->tags.begin(), e->tags.end(), t) != e->tags.end();
			blocks.push_back({ { "toggle", "#" + t }, { "to", "tag:{on}:" + t }, { "on", on } });
		}
		return { { "id", "tags:" + e->id }, { "title", T("标签", "Tags") }, { "back", "details" }, { "blocks", blocks } };
	}

	json PhotosPage()
	{
		const Entry* e = Find(g_entry);
		if (!e) return HomePage();
		json blocks = json::array();
		blocks.push_back(Link(T("拍新照片", "Take a new photo"), "shoot", T("打开相机；拍好回来，新照片会加进这篇日记", "Opens the camera; the new photo joins this entry when you come back"), "E722"));
		blocks.push_back({ { "note", json(L("已选 ", "Picked ") + std::to_string(e->photos.size()) + " / " + std::to_string(kMaxPhotos) +
			L("。方向键选择，Enter 添加或移除（打勾的已添加）。最近 40 张，最新的在前。", ". Arrows pick, Enter adds or removes (checked: added). The latest 40, newest first.")) } });
		int n = 0;
		for (auto it = g_photoList.begin(); it != g_photoList.end() && n < 40; ++it) {
			if (!it->is_object() || !(*it).contains("path")) continue;
			const auto path = (*it)["path"].get<std::string>();
			const bool on = std::find(e->photos.begin(), e->photos.end(), path) != e->photos.end();
			// a masonry grid like the Gallery's (phone block "tile"); added photos carry a check badge
			json b{ { "tile", path }, { "to", "photo:" + std::to_string(n) }, { "on", on } };
			const auto place = it->value("place", std::string{});
			if (!place.empty()) b["sub"] = place;
			blocks.push_back(b);
			++n;
		}
		if (!n) blocks.push_back({ { "note", T("没有照片。用手机相机或拍照模式拍一张。", "No photos. Take one with the phone camera or photo mode.") } });
		return { { "id", "photos:" + e->id }, { "title", T("照片", "Photos") }, { "back", "details" }, { "blocks", blocks } };
	}

	// the editor's text with the selection ({[} .. {]}), the caret, the IME's unfinished text and its candidates
	std::string EditorMarkup()
	{
		const auto& t = g_ed.text;
		std::string mid;
		if (!g_ed.comp.empty()) mid += "{#F3C63E}__" + Escape(g_ed.comp) + "__{/}";
		mid += g_ed.typing ? "{|}" : "";
		struct Mark
		{
			std::size_t at;
			std::string what;
			bool        caret;
		};
		std::vector<Mark> marks;  // kept in this order at one position
		if (HasSel()) {
			marks.push_back({ Bound(SelStart()), "{[}", false });
			marks.push_back({ Bound(SelEnd()), "{]}", false });
		}
		marks.push_back({ Bound(g_ed.caret), mid, true });
		std::stable_sort(marks.begin(), marks.end(), [](const Mark& a, const Mark& b) { return a.at < b.at; });
		std::string out;
		std::size_t from = 0, caretOut = 0;
		for (const auto& m : marks) {
			out += t.substr(from, m.at - from);
			out += m.what;
			from = m.at;
			if (m.caret) caretOut = out.size();
		}
		out += t.substr(from);
		// candidates: a dim line after the caret's line
		if (!g_ed.cand.empty()) {
			const auto nl = out.find('\n', caretOut);
			const auto lineEnd = nl == std::string::npos ? out.size() : nl;
			std::string list = "{#8A96A3}";
			for (std::size_t i = 0; i < g_ed.cand.size() && i < 9; ++i) {
				const bool sel = int(i) == g_ed.candSel;
				list += (i ? "  " : "") + std::to_string(i + 1) + "." + (sel ? "==" + Escape(g_ed.cand[i]) + "==" : Escape(g_ed.cand[i]));
			}
			list += "{/}";
			out.insert(lineEnd, "\n" + list);
		}
		return out;
	}

	json EditorPage()
	{
		json blocks = json::array();
		json prompts;
		std::string title;
		if (g_ed.field == "body") title = L("写日记", "Write");
		else if (g_ed.field == "tag") title = L("新标签", "New tag");
		else if (g_ed.field == "activity") title = L("活动", "Activity");
		else if (g_ed.field == "place") title = L("地点", "Place");
		else if (g_ed.field == "music") title = L("音乐", "Music");
		else title = L("搜索", "Search");
		if (!HasCapture()) {
			blocks.push_back({ { "p", T("需要更新 StarPhone Pro Max：这个版本还不能用实体键盘打字。", "Update StarPhone Pro Max: this version cannot type with the real keyboard yet.") } });
		} else if (!g_ed.typing) {
			blocks.push_back({ { "note", T("正在连接键盘…", "Connecting the keyboard…") } });
		}
		// under the text: what was refused (paste, length), and the length once it nears the limit
		auto status = [&] {
			if (!g_ed.notice.empty()) blocks.push_back({ { "rich", "{#FF8A65}" + Escape(g_ed.notice) + "{/}" }, { "size", "s" } });
			if (const int n = ShownChars(g_ed.text); n * 10 >= MaxChars() * 8) {
				blocks.push_back({ { "note", std::to_string(n) + " / " + std::to_string(MaxChars()) } });
			}
		};
		if (g_ed.line) {
			blocks.push_back({ { "rich", "## " + EditorMarkup() } });
			status();
			prompts = json::array({ json::array({ "Enter", T("确定", "OK") }), json::array({ "Esc", T("取消", "Cancel") }) });
		} else {
			if (g_ed.field == "body") {  // the entry's photos above the text (pictures only)
				if (const Entry* e = Find(g_entry)) {
					PhotoRow(blocks, *e);
				}
			}
			blocks.push_back({ { "rich", EditorMarkup() } });
			status();
			blocks.push_back({ { "hr", true } });
			if (g_prefs.hints) {
				blocks.push_back({ { "note", T("Ctrl+B 粗体 · Ctrl+U 下划线 · Ctrl+D 删除线 · Ctrl+H 高亮 · Ctrl+1 / 2 标题 · Ctrl+L 列表 · Ctrl+T 待办 · Ctrl+Q 引用 · Ctrl+Enter 勾选 · Ctrl+P 拍照 · Ctrl+E 活动、地点、音乐、标签、照片 · Shift+方向键 选择 · Ctrl+A 全选 · Ctrl+C / X / V 复制 / 剪切 / 粘贴 · Ctrl+Z 撤销 · Ctrl+Y 重做",
					"Ctrl+B bold · Ctrl+U underline · Ctrl+D strike · Ctrl+H highlight · Ctrl+1 / 2 heading · Ctrl+L list · Ctrl+T to-do · Ctrl+Q quote · Ctrl+Enter check · Ctrl+P photo · Ctrl+E activity, place, music, tags, photos · Shift+arrows select · Ctrl+A select all · Ctrl+C / X / V copy / cut / paste · Ctrl+Z undo · Ctrl+Y redo") } });
			}
			prompts = json::array({ json::array({ "Esc", T("完成", "Done") }), json::array({ "Ctrl+B", T("粗体", "Bold") }), json::array({ "Ctrl+E", T("详情", "Details") }) });
		}
		return { { "id", "editor:" + g_ed.field }, { "title", title }, { "back", "ed:done" }, { "prompts", prompts }, { "blocks", blocks } };
	}

	// Settings > App settings > StarNote
	json SettingsPage()
	{
		json blocks = json::array();
		blocks.push_back({ { "choice", { T("游戏纪年", "Game calendar"), T("现实时间", "Real time") } }, { "label", T("日记日期", "Entry dates") },
			{ "to", "pref:dates:{i}" }, { "selected", g_prefs.realDates ? 1 : 0 }, { "tabs", true } });
		blocks.push_back({ { "toggle", T("记下正在播放的音乐", "Keep the music playing") }, { "to", "pref:music:{on}" }, { "on", g_prefs.autoMusic },
			{ "sub", T("新日记自动填上音乐", "New entries get the track playing") } });
		blocks.push_back({ { "toggle", T("列表显示照片", "Photos in lists") }, { "to", "pref:thumbs:{on}" }, { "on", g_prefs.thumbs },
			{ "sub", T("关掉后长列表更快", "Long lists are faster without") } });
		blocks.push_back({ { "toggle", T("写作时显示快捷键", "Shortcut keys while writing") }, { "to", "pref:hints:{on}" }, { "on", g_prefs.hints } });
		int sel = 1;
		for (int i = 0; i < 3; ++i) sel = kPageSizes[i] == g_prefs.pageSize ? i : sel;
		blocks.push_back({ { "choice", { "30", "50", "100" } }, { "label", T("列表每次载入篇数", "Entries per list page") }, { "to", "pref:page:{i}" },
			{ "selected", sel }, { "tabs", true } });
		if (g_loaded) blocks.push_back({ { "kv", { T("这个角色的日记", "This character's entries"), std::to_string(g_entries.size()) } } });
		return { { "id", "settings" }, { "title", T("星记设置", "StarNote settings") }, { "back", "home" }, { "blocks", blocks } };
	}

	json DeletePage()
	{
		return HomePage();  // never shown: deleting goes through a dialog
	}

	void Show()
	{
		if (LangCode() != g_trCode) LoadLang(), NameTile();  // the phone's language may change without telling
		json page;
		switch (g_page) {
		case Page::kHome: page = HomePage(); break;
		case Page::kList: page = ListPage(); break;
		case Page::kEntry: page = EntryPage(); break;
		case Page::kEditor: page = EditorPage(); break;
		case Page::kDetails: page = DetailsPage(); break;
		case Page::kActivity: page = ActivityPage(); break;
		case Page::kTags: page = TagsPage(); break;
		case Page::kPhotos: page = PhotosPage(); break;
		case Page::kDelete: page = DeletePage(); break;
		case Page::kSettings: page = SettingsPage(); break;
		}
		if (!g_anim.empty()) page["anim"] = g_anim;
		g_anim.clear();
		g_api->SetPage(g_app, page.dump().c_str());
	}

	void UpdateWidget()
	{
		if (!g_api || g_api->size < offsetof(StarPhoneAPI, SetWidget) + sizeof(void*)) return;
		const int streak = g_loaded ? Streak() : 0;
		g_api->SetWidget(g_app, streak >= 2 ? (L("连续写了 ", "") + std::to_string(streak) + L(" 天", "-day streak")).c_str() : "");
	}

	// ---- editor actions ----
	struct Snap  // one undo step: the text before it, with its caret and selection
	{
		std::string text;
		std::size_t caret = 0, anchor = std::string::npos;
	};
	std::vector<Snap> g_undo, g_redo;
	int               g_lastKind = 0;  // the last change: 1 typing, 2 deleting one character (runs of them are one step)
	bool              g_keepHistory = false;  // back to writing the same entry (after Ctrl+E / Ctrl+P): undo goes on

	void OpenEditor(const std::string& a_field, std::string a_text, bool a_line, Page a_back)
	{
		if (!g_keepHistory) g_undo.clear(), g_redo.clear();
		g_keepHistory = false;
		g_lastKind = 0;
		g_ed = {};
		g_ed.field = a_field;
		g_ed.text = std::move(a_text);
		g_ed.caret = g_ed.text.size();
		g_ed.line = a_line;
		g_ed.back = a_back;
		Go(Page::kEditor);
		if (HasCapture()) g_api->TextCapture(g_app, 1);  // STARPHONE_EVENT_CAPTURE says when it is on
	}

	void SaveBody()
	{
		if (Entry* e = Find(g_entry)) {
			if (e->body != g_ed.text) {
				e->body = g_ed.text;
				e->edited = NowMs();
				SaveEntry(*e);
			}
		}
		g_ed.dirty = false;
	}

	void FinishEditor(bool a_ok)
	{
		if (HasCapture()) g_api->TextCapture(g_app, 0);  // also a request that has not started yet
		g_ed.typing = false;
		g_api->SetTimer(g_app, "autosave", 0, 0);
		std::string value = g_ed.text;
		while (!value.empty() && (value.back() == ' ' || value.back() == '\n')) value.pop_back();
		Page next = g_ed.back;
		if (g_ed.field == "body") {
			SaveBody();
			// an empty new entry is not kept
			if (Entry* e = Find(g_entry); e && Plain(e->body).find_first_not_of(" \n") == std::string::npos && e->photos.empty()) {
				g_api->StoreSet(g_app, STARPHONE_STORE_CHARACTER, ("e:" + e->id).c_str(), nullptr);
				std::erase_if(g_entries, [&](const Entry& x) { return x.id == g_entry; });
				SaveIds();
				next = Page::kHome;
			}
		} else if (a_ok && (g_ed.field == "place" || g_ed.field == "music")) {
			if (Entry* e = Find(g_entry)) {
				(g_ed.field == "place" ? e->place : e->music) = Plain(value);
				if (g_ed.field == "place" && !value.empty()) e->locationId.clear();
				e->edited = NowMs();
				SaveEntry(*e);
			}
		} else if (a_ok && !value.empty()) {
			const auto plain = Plain(value);
			if (g_ed.field == "tag") {
				if (Entry* e = Find(g_entry); e && std::find(e->tags.begin(), e->tags.end(), plain) == e->tags.end()) {
					e->tags.push_back(plain);
					SaveEntry(*e);
				}
			} else if (g_ed.field == "activity") {
				if (Entry* e = Find(g_entry)) {
					e->activity = plain;
					SaveEntry(*e);
				}
			} else if (g_ed.field == "search") {
				g_filterKind = "search";
				g_filterValue = plain;
				next = Page::kList;
			}
		}
		UpdateWidget();
		Go(next, "pop");
	}

	std::size_t LineStart(std::size_t a_i)
	{
		const auto p = g_ed.text.rfind('\n', a_i == 0 ? std::string::npos : a_i - 1);
		return a_i == 0 || p == std::string::npos ? 0 : p + 1;
	}
	std::size_t LineEnd(std::size_t a_i)
	{
		const auto p = g_ed.text.find('\n', a_i);
		return p == std::string::npos ? g_ed.text.size() : p;
	}

	void Insert(const std::string& a_s)
	{
		g_ed.text.insert(g_ed.caret, a_s);
		g_ed.caret += a_s.size();
		g_ed.dirty = true;
	}

	// a line marker on / off for the caret's line ("# ", "- ", ...); other markers are replaced
	void ToggleLine(const char* a_prefix)
	{
		const std::size_t s = LineStart(g_ed.caret);
		const std::string line = g_ed.text.substr(s, LineEnd(s) - s);
		std::size_t       old = 0;
		for (const char* p : { "## ", "# ", "- ", "> ", "[ ] ", "[x] ", "[X] " }) {
			if (line.rfind(p, 0) == 0) {
				old = std::char_traits<char>::length(p);
				break;
			}
		}
		const bool same = old && line.compare(0, old, a_prefix) == 0;
		g_ed.anchor = std::string::npos;
		g_ed.text.erase(s, old);
		std::size_t caret = g_ed.caret >= s + old ? g_ed.caret - old : s;
		if (!same) {
			g_ed.text.insert(s, a_prefix);
			caret += std::char_traits<char>::length(a_prefix);
		}
		g_ed.caret = caret;
		g_ed.dirty = true;
	}

	void Wrap(const char* a_mark)  // a pair of inline markers with the caret between them
	{
		const std::string m = a_mark;
		Insert(m + m);
		g_ed.caret -= m.size();
	}

	// Inline markers (** __ ~~ ==) are not drawn, so the caret never stops inside or between them: it steps over
	// them, and Backspace / Delete remove the character next to them. A pair left with nothing inside goes away.
	bool MarkAt(std::size_t a_i)
	{
		// scanned from the start, as the page reads it: "****" is two markers (0 and 2), never one at 1
		const auto& t = g_ed.text;
		std::size_t i = 0;
		while (i + 1 < t.size() && i <= a_i) {
			const char ch = t[i];
			if (ch == '\\') {
				i += 2;
				continue;
			}
			if (ch == t[i + 1] && (ch == '*' || ch == '_' || ch == '~' || ch == '=')) {
				if (i == a_i) return true;
				i += 2;
				continue;
			}
			++i;
		}
		return false;
	}

	std::size_t SkipMarksRight(std::size_t a_c)
	{
		while (MarkAt(a_c)) a_c += 2;
		return a_c;
	}

	std::size_t SkipMarksLeft(std::size_t a_c)
	{
		while (a_c >= 2 && MarkAt(a_c - 2)) a_c -= 2;
		return a_c;
	}

	// the caret is never between the two characters of a marker
	// the line marker at a line start ("# ", "- ", "[ ] ", ...): drawn as a heading, bullet or box, so the caret never
	// stands inside it either (one-line fields have none)
	std::size_t PrefixLen(std::size_t a_lineStart)
	{
		if (g_ed.line) return 0;
		for (const char* p : { "## ", "# ", "- ", "> ", "[ ] ", "[x] ", "[X] " }) {
			if (g_ed.text.compare(a_lineStart, std::char_traits<char>::length(p), p) == 0) return std::char_traits<char>::length(p);
		}
		return 0;
	}

	void SnapCaret()
	{
		if (g_ed.caret > 0 && MarkAt(g_ed.caret - 1)) --g_ed.caret;
		const std::size_t s = LineStart(g_ed.caret), p = PrefixLen(s);
		if (g_ed.caret < s + p) g_ed.caret = s + p;
	}

	// empty pairs ("****") go away, the caret kept in place
	void DropEmptyPairs()
	{
		auto& t = g_ed.text;
		for (const char* m : { "****", "____", "~~~~", "====" }) {
			for (auto p = t.find(m); p != std::string::npos; p = t.find(m, p)) {
				if (!MarkAt(p) || !MarkAt(p + 2)) {
					++p;
					continue;
				}
				t.erase(p, 4);
				if (g_ed.caret > p + 4) g_ed.caret -= 4;
				else if (g_ed.caret > p) g_ed.caret = p;
			}
		}
	}

	// ---- selection, clipboard, undo ----
	constexpr const char* kMarks[] = { "**", "__", "~~", "==" };

	// how many inline markers of each kind (kMarks order) start in [a_from, a_to): an odd count toggles that style
	std::array<int, 4> MarkCounts(std::size_t a_from, std::size_t a_to)
	{
		std::array<int, 4> n{};
		const auto&        t = g_ed.text;
		for (std::size_t i = 0; i < a_to && i < t.size();) {
			if (t[i] == '\\') {
				i = NextChar(t, i + 1);
				continue;
			}
			bool mark = false;
			for (int k = 0; k < 4; ++k) {
				if (t.compare(i, 2, kMarks[k]) == 0) {
					if (i >= a_from) ++n[std::size_t(k)];
					mark = true;
					break;
				}
			}
			i = mark ? i + 2 : NextChar(t, i);
		}
		return n;
	}

	// the selection as markup that stands on its own: styles open at its start are opened, the ones left open closed
	std::string SelMarkup()
	{
		const std::size_t s = Bound(SelStart()), e = Bound(SelEnd());
		const auto        before = MarkCounts(0, s), inside = MarkCounts(s, e);
		std::string       open, close;
		for (std::size_t k = 0; k < 4; ++k) {
			if (before[k] % 2) open += kMarks[k];
			if ((before[k] + inside[k]) % 2) close += kMarks[k];
		}
		return open + g_ed.text.substr(s, e - s) + close;
	}

	// the selection goes; a style marker in it that opened or closed a style outside it stays, so the rest keeps its look
	void DeleteSel()
	{
		if (!HasSel()) {
			g_ed.anchor = std::string::npos;
			return;
		}
		const std::size_t s = Bound(SelStart()), e = Bound(SelEnd());
		const auto        inside = MarkCounts(s, e);
		std::string       keep;
		for (std::size_t k = 0; k < 4; ++k) {
			if (inside[k] % 2) keep += kMarks[k];
		}
		g_ed.text.replace(s, e - s, keep);
		g_ed.caret = s;
		g_ed.anchor = std::string::npos;
		g_ed.dirty = true;
		DropEmptyPairs();
	}

	void CopySel()
	{
		if (!HasSel()) return;
		const std::string markup = SelMarkup();
		Clip::Set(Plain(markup), markup);  // other programs get the plain text, StarNote the styles too
	}

	// StarNote markup from the clipboard, made safe: only the journal's own markup survives (any other "{...}" is
	// escaped into text), characters the phone cannot draw go, and a style left open is closed
	std::string SanitizeRich(const std::string& a_s, bool& a_dropped)
	{
		std::string out;
		for (std::size_t i = 0; i < a_s.size();) {
			if (a_s[i] == '\\' && i + 1 < a_s.size()) {
				const std::size_t n = NextChar(a_s, i + 1);
				const std::string ch = CleanText(a_s.substr(i + 1, n - i - 1), a_dropped);
				if (!ch.empty() && ch != "\n") out += "\\" + ch;
				i = n;
				continue;
			}
			const std::size_t n = NextChar(a_s, i);
			const std::string ch = CleanText(a_s.substr(i, n - i), a_dropped);
			if (ch == "{") out += "\\{";
			else out += ch;
			i = n;
		}
		std::array<int, 4> count{};
		for (std::size_t i = 0; i + 1 < out.size();) {
			if (out[i] == '\\') {
				i = NextChar(out, i + 1);
				continue;
			}
			bool mark = false;
			for (std::size_t k = 0; k < 4; ++k) {
				if (out.compare(i, 2, kMarks[k]) == 0) {
					++count[k];
					mark = true;
					break;
				}
			}
			i = mark ? i + 2 : NextChar(out, i);
		}
		for (std::size_t k = 0; k < 4; ++k) {
			if (count[k] % 2) out += kMarks[k];
		}
		return out;
	}

	// Ctrl+V: plain text, or StarNote's own rich text; nothing else (pictures, files) and nothing too big
	void Paste()
	{
		const auto clip = Clip::Get(kMaxClipBytes);
		if (clip.tooBig) {
			g_ed.notice = L("剪贴板里的文字太长，没有粘贴。", "The clipboard text is too long to paste.");
			return g_api->Sound(g_app, "back");
		}
		bool        dropped = false;
		std::string clean;
		for (const char c : clip.text) {
			if (c == '\t') clean += "    ";
			else clean += c;
		}
		clean = CleanText(clean, dropped);
		if (clean.empty()) {
			g_ed.notice = clip.hasText ? L("剪贴板里没有能显示的文字。", "The clipboard has no text the phone can show.")
			                           : L("只能粘贴文字。", "Only text can be pasted.");
			return g_api->Sound(g_app, "back");
		}
		// a copy from StarNote keeps its styles (when it still matches the plain text); text from elsewhere is plain
		std::string ins;
		if (!clip.rich.empty()) {
			bool              richDropped = false;
			const std::string rich = SanitizeRich(clip.rich, richDropped);
			if (Plain(rich) == clean) ins = rich;
		}
		if (ins.empty()) ins = Escape(clean);
		if (g_ed.line) std::replace(ins.begin(), ins.end(), '\n', ' ');
		DeleteSel();
		g_ed.text.insert(g_ed.caret, ins);
		g_ed.caret += ins.size();
		g_ed.dirty = true;
		DropEmptyPairs();
		if (dropped) g_ed.notice = L("已去掉手机显示不了的字符（表情等）。", "Characters the phone cannot show (emoji and such) were left out.");
	}

	void SelectAll()
	{
		g_ed.anchor = 0;
		g_ed.caret = g_ed.text.size();
	}

	// Ctrl+B / U / D / H on a selection: the markers around it, the text inside kept selected
	void WrapSel(const char* a_mark)
	{
		const std::string m = a_mark;
		const std::size_t s = Bound(SelStart()), e = Bound(SelEnd());
		g_ed.text.insert(e, m);
		g_ed.text.insert(s, m);
		g_ed.anchor = s + m.size();
		g_ed.caret = e + m.size();
		g_ed.dirty = true;
	}

	void Restore(std::vector<Snap>& a_from, std::vector<Snap>& a_to)
	{
		if (a_from.empty()) {
			g_api->Sound(g_app, "back");
			return;
		}
		a_to.push_back({ g_ed.text, g_ed.caret, g_ed.anchor });
		Snap s = std::move(a_from.back());
		a_from.pop_back();
		g_ed.text = std::move(s.text);
		g_ed.caret = std::min(s.caret, g_ed.text.size());
		g_ed.anchor = s.anchor;
		g_ed.comp.clear();
		g_ed.cand.clear();
		g_ed.dirty = true;
		g_lastKind = 0;
	}

	// a change that makes the text longer than the limit is taken back (shortening an old, longer text is fine)
	bool WithinLimit(const Snap& a_before)
	{
		const int n = ShownChars(g_ed.text);
		if (n <= MaxChars() || n <= ShownChars(a_before.text)) return true;
		g_ed.text = a_before.text;
		g_ed.caret = std::min(a_before.caret, g_ed.text.size());
		g_ed.anchor = a_before.anchor;
		g_ed.notice = L("最多 ", "At most ") + std::to_string(MaxChars()) + L(" 字。", " characters.");
		g_api->Sound(g_app, "back");
		return false;
	}

	// after a key or typed text: one undo step for a change (a run of typing or of Backspace is one step)
	void Changed(const Snap& a_before, int a_kind)
	{
		if (a_before.text == g_ed.text) {
			if (a_before.caret != g_ed.caret) g_lastKind = 0;  // the caret moved: the next typing is a new step
			return;
		}
		if (!a_kind || a_kind != g_lastKind || g_undo.empty()) {
			g_undo.push_back(a_before);
			if (g_undo.size() > 300) g_undo.erase(g_undo.begin());
		}
		g_redo.clear();
		g_lastKind = a_kind;
	}

	// Ctrl+E while writing: the body is kept, the details page opens, its Back goes on writing
	void PauseForDetails(bool a_show = true)
	{
		if (g_ed.field != "body" || !Find(g_entry)) return;
		SaveBody();
		g_bodyCaret = g_ed.caret;
		if (HasCapture()) g_api->TextCapture(g_app, 0);
		g_api->SetTimer(g_app, "autosave", 0, 0);
		g_ed.typing = false;
		g_ed.comp.clear();
		g_ed.cand.clear();
		g_detailsFromEditor = true;
		if (a_show) Go(Page::kDetails);
		else g_page = Page::kDetails;
	}

	void ResumeWriting()
	{
		const Entry* e = Find(g_entry);
		g_detailsFromEditor = false;
		if (!e) return Go(Page::kHome, "pop");
		g_keepHistory = true;
		OpenEditor("body", e->body, false, Page::kEntry);
		if (g_bodyCaret <= g_ed.text.size()) g_ed.caret = g_bodyCaret;
		g_bodyCaret = std::string::npos;
		Show();
	}

	bool MoveKey(int a_vk)
	{
		switch (a_vk) {
		case STARPHONE_VK_LEFT:
		case STARPHONE_VK_RIGHT:
		case STARPHONE_VK_UP:
		case STARPHONE_VK_DOWN:
		case STARPHONE_VK_HOME:
		case STARPHONE_VK_END:
		case STARPHONE_VK_PRIOR:
		case STARPHONE_VK_NEXT: return true;
		default: return false;
		}
	}

	void EditKeyInner(int a_vk, int a_mods)
	{
		auto&      t = g_ed.text;
		const bool ctrl = a_mods & STARPHONE_MOD_CTRL;
		const bool shift = a_mods & STARPHONE_MOD_SHIFT;
		if (a_vk == STARPHONE_VK_ESCAPE) return FinishEditor(!g_ed.line);  // a one-line field: Esc cancels
		if (MoveKey(a_vk)) {
			// Shift + a move selects from where the caret was; a plain Left / Right ends a selection at its edge
			if (shift) {
				if (g_ed.anchor == std::string::npos) g_ed.anchor = g_ed.caret;
			} else if (HasSel() && !ctrl && (a_vk == STARPHONE_VK_LEFT || a_vk == STARPHONE_VK_RIGHT)) {
				g_ed.caret = a_vk == STARPHONE_VK_LEFT ? SelStart() : SelEnd();
				g_ed.anchor = std::string::npos;
				SnapCaret();
				Show();
				return;
			} else {
				g_ed.anchor = std::string::npos;
			}
		} else if (!HasSel()) {
			g_ed.anchor = std::string::npos;  // an empty selection is none: what comes next must not select
		}
		if (ctrl) {
			if (g_ed.line && a_vk != 'S' && a_vk != 'A' && a_vk != 'C' && a_vk != 'X' && a_vk != 'V' && !MoveKey(a_vk)) return;
			switch (a_vk) {
			case 'A': SelectAll(); break;
			case 'C': CopySel(); return;
			case 'X':
				if (!HasSel()) return;
				CopySel();
				DeleteSel();
				break;
			case 'V': Paste(); break;
			case 'B': HasSel() ? WrapSel("**") : Wrap("**"); break;
			case 'U': HasSel() ? WrapSel("__") : Wrap("__"); break;
			case 'D': HasSel() ? WrapSel("~~") : Wrap("~~"); break;
			case 'H': HasSel() ? WrapSel("==") : Wrap("=="); break;
			case '1': ToggleLine("# "); break;
			case '2': ToggleLine("## "); break;
			case 'L': ToggleLine("- "); break;
			case 'T': ToggleLine("[ ] "); break;
			case 'Q': ToggleLine("> "); break;
			case 'S': return FinishEditor(true);
			case 'E': return PauseForDetails();
			case 'P':  // a photo now: the camera, then back to writing with the photo in the entry
				if (g_ed.field != "body" || !HasFetch()) return;
				if (const Entry* e = Find(g_entry); !e || e->photos.size() >= kMaxPhotos) {
					g_api->Sound(g_app, "back");  // full
					return;
				}
				PauseForDetails(false);
				g_api->Fetch(g_app, "photos", "pre-shot");
				return;
			case STARPHONE_VK_RETURN: {  // tick / untick a to-do
				const std::size_t s = LineStart(g_ed.caret);
				if (t.compare(s, 4, "[ ] ") == 0) t[s + 1] = 'x', g_ed.dirty = true;
				else if (t.compare(s, 4, "[x] ") == 0 || t.compare(s, 4, "[X] ") == 0) t[s + 1] = ' ', g_ed.dirty = true;
				break;
			}
			case STARPHONE_VK_HOME: g_ed.caret = 0; break;
			case STARPHONE_VK_END: g_ed.caret = t.size(); break;
			default: return;
			}
			Show();
			return;
		}
		if (HasSel()) {
			if (a_vk == STARPHONE_VK_BACK || a_vk == STARPHONE_VK_DELETE) {
				DeleteSel();
				SnapCaret();
				Show();
				return;
			}
			if (a_vk == STARPHONE_VK_RETURN || a_vk == STARPHONE_VK_TAB) DeleteSel();  // replaced by what the key puts in
		}
		switch (a_vk) {
		case STARPHONE_VK_BACK: {
			SnapCaret();
			if (const std::size_t s = LineStart(g_ed.caret), p = PrefixLen(s); p && g_ed.caret == s + p) {
				t.erase(s, p);  // Backspace right after a line marker takes the whole marker
				g_ed.caret = s;
				g_ed.dirty = true;
				Show();
				return;  // not snapped back over the next line's marker
			}
			const std::size_t c = SkipMarksLeft(g_ed.caret);
			if (c < g_ed.caret && MarkAt(g_ed.caret) && t.compare(g_ed.caret - 2, 2, t, g_ed.caret, 2) == 0 && c + 2 == g_ed.caret) {
				// the caret in an empty pair (just made with Ctrl+B ...): the pair goes
				t.erase(c, 4);
				g_ed.caret = c;
				g_ed.dirty = true;
			} else if (c > 0) {
				const auto p = PrevChar(t, c);
				t.erase(p, c - p);
				g_ed.caret -= c - p;
				g_ed.dirty = true;
				DropEmptyPairs();
			}
			break;
		}
		case STARPHONE_VK_DELETE: {
			SnapCaret();
			const std::size_t c = SkipMarksRight(g_ed.caret);
			if (c < t.size() && t[c] == '\n') {
				t.erase(c, 1 + PrefixLen(c + 1));  // joining the next line: its marker goes too
				g_ed.dirty = true;
			} else if (c < t.size()) {
				t.erase(c, NextChar(t, c) - c);
				g_ed.dirty = true;
				DropEmptyPairs();
			}
			break;
		}
		case STARPHONE_VK_LEFT: {
			SnapCaret();
			if (const std::size_t s = LineStart(g_ed.caret); g_ed.caret == s + PrefixLen(s)) {
				g_ed.caret = s > 0 ? s - 1 : g_ed.caret;  // from a line's first character to the end of the line above
				break;
			}
			const std::size_t c = SkipMarksLeft(g_ed.caret);
			g_ed.caret = c > 0 ? PrevChar(t, c) : c;
			break;
		}
		case STARPHONE_VK_RIGHT: {
			SnapCaret();
			const std::size_t c = SkipMarksRight(g_ed.caret);
			g_ed.caret = c < t.size() ? NextChar(t, c) : c;
			break;
		}
		case STARPHONE_VK_HOME: g_ed.caret = LineStart(g_ed.caret); break;
		case STARPHONE_VK_END: g_ed.caret = LineEnd(g_ed.caret); break;
		case STARPHONE_VK_PRIOR: g_ed.caret = 0; break;
		case STARPHONE_VK_NEXT: g_ed.caret = t.size(); break;
		case STARPHONE_VK_UP:
		case STARPHONE_VK_DOWN: {
			const std::size_t s = LineStart(g_ed.caret);
			const int         col = Chars(t, s, g_ed.caret);
			if (a_vk == STARPHONE_VK_UP) {
				if (s == 0) {
					g_ed.caret = 0;
					break;
				}
				const std::size_t ps = LineStart(s - 1);
				g_ed.caret = Advance(t, ps, col, s - 1);
			} else {
				const std::size_t e = LineEnd(g_ed.caret);
				if (e >= t.size()) {
					g_ed.caret = t.size();
					break;
				}
				g_ed.caret = Advance(t, e + 1, col, LineEnd(e + 1));
			}
			break;
		}
		case STARPHONE_VK_RETURN: {
			if (g_ed.line) {
				// an empty tag, activity or search is not a value: Enter waits for text (Esc cancels); place and music may be cleared
				if (Plain(t).find_first_not_of(' ') == std::string::npos && g_ed.field != "place" && g_ed.field != "music") return;
				return FinishEditor(true);
			}
			// lists go on: the same marker on the new line; Enter on an empty item ends the list
			const std::size_t s = LineStart(g_ed.caret);
			const std::string line = t.substr(s, LineEnd(s) - s);
			std::string       marker;
			for (const char* p : { "- ", "> ", "[ ] ", "[x] ", "[X] " }) {
				if (line.rfind(p, 0) == 0) marker = p;
			}
			if (marker == "[x] " || marker == "[X] ") marker = "[ ] ";
			if (!marker.empty() && line.size() == std::string(marker).size() && g_ed.caret == s + line.size()) {
				t.erase(s, line.size());
				g_ed.caret = s;
				g_ed.dirty = true;
				break;
			}
			Insert("\n" + marker);
			break;
		}
		case STARPHONE_VK_TAB: Insert("    "); break;
		default: return;
		}
		SnapCaret();
		Show();
	}

	void EditKey(int a_vk, int a_mods)
	{
		const bool ctrl = a_mods & STARPHONE_MOD_CTRL, shift = a_mods & STARPHONE_MOD_SHIFT;
		if (ctrl && (a_vk == 'Z' || a_vk == 'Y')) {
			if (a_vk == 'Y' || shift) Restore(g_redo, g_undo);  // Ctrl+Y, Ctrl+Shift+Z: redo
			else Restore(g_undo, g_redo);
			SnapCaret();
			Show();
			return;
		}
		const Snap before{ g_ed.text, g_ed.caret, g_ed.anchor };
		const bool one = !ctrl && !HasSel() && (a_vk == STARPHONE_VK_BACK || a_vk == STARPHONE_VK_DELETE);
		g_ed.notice.clear();
		EditKeyInner(a_vk, a_mods);
		if (g_page != Page::kEditor) return;
		if (!WithinLimit(before)) return Show();
		Changed(before, one ? 2 : 0);
		if (!g_ed.notice.empty()) Show();  // set after the key's own redraw (paste)
	}

	void Composed(const std::string& a_json)
	{
		const json j = json::parse(a_json, nullptr, false);
		if (!j.is_object()) return;
		g_ed.comp = j.value("text", std::string{});
		g_ed.cand.clear();
		if (j.contains("cand") && j["cand"].is_array()) {
			for (const auto& c : j["cand"]) if (c.is_string()) g_ed.cand.push_back(c.get<std::string>());
		}
		if (g_ed.comp.empty()) g_ed.cand.clear();
		g_ed.candSel = j.value("sel", -1);
		Show();
	}

	// ---- events ----
	void NewEntry()
	{
		Entry e;
		e.created = e.edited = NowMs();
		e.id = std::to_string(e.created);
		Capture(e);
		g_entries.insert(g_entries.begin(), e);
		SaveEntry(e);
		SaveIds();
		g_entry = e.id;
		g_entryBack = Page::kHome;
		OpenEditor("body", "", false, Page::kEntry);
	}

	void OnLink(const std::string& to)
	{
		auto starts = [&](const char* p) { return to.rfind(p, 0) == 0; };
		Entry* e = Find(g_entry);
		if (starts("tab:")) {
			g_tab = std::atoi(to.c_str() + 4);
			g_limit = 0;
			Show();
		} else if (to == "home") {
			Go(Page::kHome, "pop");
		} else if (to == "new") {
			NewEntry();
		} else if (to == "search") {
			OpenEditor("search", "", true, g_page == Page::kList ? Page::kList : Page::kHome);
		} else if (starts("filter:")) {
			const auto rest = to.substr(7);
			const auto colon = rest.find(':');
			g_filterKind = rest.substr(0, colon);
			g_filterValue = colon == std::string::npos ? std::string{} : rest.substr(colon + 1);
			g_limit = 0;
			Go(Page::kList);
		} else if (to == "more") {
			g_limit = (g_limit > 0 ? g_limit : g_prefs.pageSize) + g_prefs.pageSize;
			Show();
		} else if (starts("pref:")) {
			const auto rest = to.substr(5);
			const auto colon = rest.find(':');
			const auto key = rest.substr(0, colon);
			const int  v = colon == std::string::npos ? 0 : std::atoi(rest.c_str() + colon + 1);
			if (key == "dates") g_prefs.realDates = v == 1;
			else if (key == "music") g_prefs.autoMusic = v != 0;
			else if (key == "thumbs") g_prefs.thumbs = v != 0;
			else if (key == "hints") g_prefs.hints = v != 0;
			else if (key == "page") g_prefs.pageSize = kPageSizes[std::clamp(v, 0, 2)];
			SavePrefs();
			Show();
		} else if (to == "up") {
			Go(g_entryBack, "pop");
		} else if (starts("open:")) {
			g_entryBack = g_page == Page::kList ? Page::kList : Page::kHome;
			g_entry = to.substr(5);
			g_detailsFromEditor = false;
			Go(Page::kEntry);
		} else if (to == "entry") {
			if (g_detailsFromEditor && g_page == Page::kDetails) ResumeWriting();
			else Go(Page::kEntry, "pop");
		} else if (to == "edit" && e) {
			g_detailsFromEditor = false;
			OpenEditor("body", e->body, false, Page::kEntry);
		} else if (to == "ed:done") {
			FinishEditor(!g_ed.line);
		} else if (to == "details" && e) {
			if (g_page == Page::kEntry) g_detailsFromEditor = false;
			Go(Page::kDetails, g_page == Page::kEntry ? "push" : "pop");
		} else if (starts("star:") && e) {
			e->starred = to.back() == '1';
			SaveEntry(*e);
			Show();
		} else if (to == "delete" && e) {
			g_api->OpenDialog(g_app, "delete", L("删除日记", "Delete entry").c_str(),
				(L("“", "\"") + e->Title() + L("”将被永久删除。", "\" will be deleted for good.")).c_str(), L("删除", "Delete").c_str(), L("取消", "Cancel").c_str());
		} else if (to == "activity" && e) {
			if (HasFetch()) g_api->Fetch(g_app, "quests", "questlist");
			Go(Page::kActivity);
		} else if (starts("act:") && e) {
			e->activity = to.substr(4);
			SaveEntry(*e);
			Go(Page::kDetails, "pop");
		} else if (to == "act-custom" && e) {
			bool preset = false;
			for (const auto& a : kActivities) preset |= e->activity == a.key;
			OpenEditor("activity", preset ? std::string{} : e->activity, true, Page::kDetails);
		} else if (to == "place-now" && e) {
			// where, coordinates, altitude and weather from now (game time and the rest stay)
			e->system = Query("system"), e->planet = Query("planet"), e->place = Query("place");
			e->locationId = Query("location_id");
			e->gps = Query("gps") == "1";
			if (e->gps) e->lat = std::atof(Query("lat").c_str()), e->lon = std::atof(Query("lon").c_str());
			e->altitude = Query("altitude");
			e->temperature = Query("temperature"), e->pressure = Query("pressure"), e->gravity = Query("gravity");
			e->edited = NowMs();
			SaveEntry(*e);
			g_api->Sound(g_app, "ok");
			Show();
		} else if (to == "music-now" && e) {
			e->music = Query("music_playing") == "1" ? Query("music_title") : std::string{};
			e->edited = NowMs();
			SaveEntry(*e);
			g_api->Sound(g_app, "ok");
			Show();
		} else if (to == "ed-place" && e) {
			OpenEditor("place", e->place, true, Page::kDetails);
		} else if (to == "ed-music" && e) {
			OpenEditor("music", e->music, true, Page::kDetails);
		} else if (starts("quest:") && e) {
			e->quest = to.substr(6);
			SaveEntry(*e);
			Go(Page::kDetails, "pop");
		} else if (to == "tags" && e) {
			Go(Page::kTags);
		} else if (to == "tag-new" && e) {
			OpenEditor("tag", "", true, Page::kTags);
		} else if (starts("tag:") && e) {
			const bool        on = to.size() > 4 && to[4] == '1';
			const std::string tag = to.size() > 6 ? to.substr(6) : std::string{};
			std::erase(e->tags, tag);
			if (on) e->tags.push_back(tag);
			SaveEntry(*e);
			Show();
		} else if (to == "photos" && e) {
			if (HasFetch()) g_api->Fetch(g_app, "photos", "photos");
			Go(Page::kPhotos);
		} else if (starts("photo:") && e) {
			// the n-th photo of the newest-first list shown
			int idx = std::atoi(to.c_str() + 6), n = 0;
			for (auto it = g_photoList.begin(); it != g_photoList.end(); ++it) {
				if (!it->is_object() || !it->contains("path")) continue;
				if (n++ != idx) continue;
				const auto path = (*it)["path"].get<std::string>();
				const auto found = std::find(e->photos.begin(), e->photos.end(), path);
				if (found != e->photos.end()) {
					e->photos.erase(found);
				} else if (e->photos.size() >= kMaxPhotos) {
					g_api->Sound(g_app, "back");  // full: remove one first
					break;
				} else {
					e->photos.push_back(path);
				}
				SaveEntry(*e);
				break;
			}
			Show();
		} else if (to == "shoot" && e) {
			if (e->photos.size() >= kMaxPhotos) g_api->Sound(g_app, "back");  // full: remove one first
			else if (HasFetch()) g_api->Fetch(g_app, "photos", "pre-shot");  // the newest photo now, then the camera
		} else if (to == "recapture" && e) {
			Capture(*e);
			SaveEntry(*e);
			g_api->Sound(g_app, "ok");
			Go(Page::kEntry, "pop");
		}
	}

	int32_t OnEvent(void*, const StarPhoneEvent* ev)
	{
		const std::string target = ev->target ? ev->target : "";
		const std::string text = ev->text ? ev->text : "";
		switch (ev->type) {
		case STARPHONE_EVENT_OPEN:
			Load();
			if (target == "settings") g_page = Page::kSettings;  // Settings > App settings
			UpdateWidget();
			if (g_page == Page::kEditor && !Find(g_entry) && g_ed.field != "search") g_page = Page::kHome;
			if (g_page == Page::kEditor && HasCapture()) g_api->TextCapture(g_app, 1);  // came back to the editor
			if (g_page != Page::kHome && g_page != Page::kList && g_page != Page::kEditor && g_page != Page::kSettings && !Find(g_entry)) g_page = Page::kHome;
			if ((g_page == Page::kPhotos || g_waitShot) && HasFetch()) g_api->Fetch(g_app, "photos", "photos");  // back from the camera
			if (g_waitShot) {
				g_shotPolls = 0;
				g_api->SetTimer(g_app, "shot", 1500, 1);  // the photo file may come a moment later
			}
			Show();
			break;
		case STARPHONE_EVENT_CLOSE:
			if (g_page == Page::kEditor && g_ed.field == "body" && g_ed.dirty) SaveBody();  // phone put away mid-sentence
			g_ed.typing = false;
			g_ed.comp.clear();
			g_ed.cand.clear();
			break;
		case STARPHONE_EVENT_LINK: OnLink(target); break;
		case STARPHONE_EVENT_KEY:
			// the controller while typing: B finishes
			if (g_page == Page::kEditor && ev->key == STARPHONE_KEY_BACK) {
				FinishEditor(!g_ed.line);
				return 1;
			}
			return 0;
		case STARPHONE_EVENT_LANGUAGE:
			LoadLang();
			NameTile();
			Show();
			break;
		case STARPHONE_EVENT_CAPTURE:
			g_ed.typing = ev->value == 1 && g_page == Page::kEditor;
			if (!ev->value) g_ed.comp.clear(), g_ed.cand.clear();
			if (g_ed.typing && g_ed.field == "body") g_api->SetTimer(g_app, "autosave", 5000, 1);
			if (g_page == Page::kEditor) Show();
			break;
		case STARPHONE_EVENT_CHAR: {
			if (g_page != Page::kEditor) break;
			const Snap  before{ g_ed.text, g_ed.caret, g_ed.anchor };
			bool        dropped = false;
			std::string typed = CleanText(text, dropped);  // emoji and the like: the phone cannot draw them
			if (g_ed.line) std::erase(typed, '\n');
			g_ed.notice.clear();
			if (typed.empty()) {
				if (dropped) g_api->Sound(g_app, "back");
				break;
			}
			const bool replacing = HasSel();
			DeleteSel();
			Insert(typed);
			if (!WithinLimit(before)) {
				Show();
				break;
			}
			Changed(before, replacing ? 0 : 1);
			if (text == " " || text == "\n") g_lastKind = 0;  // a word or a line is one undo step
			Show();
			break;
		}
		case STARPHONE_EVENT_EDITKEY:
			if (g_page == Page::kEditor) EditKey(ev->key, ev->value);
			break;
		case STARPHONE_EVENT_COMPOSE:
			if (g_page == Page::kEditor) Composed(text);
			break;
		case STARPHONE_EVENT_TIMER:
			if (target == "autosave" && g_page == Page::kEditor && g_ed.field == "body" && g_ed.dirty) SaveBody();
			if (target == "shot") {
				if (g_waitShot && HasFetch() && ++g_shotPolls <= 8) {
					g_api->Fetch(g_app, "photos", "photos");
				} else {
					g_waitShot = false;  // no photo after all
					g_api->SetTimer(g_app, "shot", 0, 0);
				}
			}
			break;
		case STARPHONE_EVENT_DIALOG:
			if (target == "delete" && ev->value == 0) {
				g_api->StoreSet(g_app, STARPHONE_STORE_CHARACTER, ("e:" + g_entry).c_str(), nullptr);
				std::erase_if(g_entries, [&](const Entry& x) { return x.id == g_entry; });
				SaveIds();
				UpdateWidget();
				Go(Page::kHome, "pop");
			}
			break;
		case STARPHONE_EVENT_FETCH: {
			if (ev->value != 1) break;
			const json j = json::parse(text, nullptr, false);
			if (target == "pre-shot" && j.is_array()) {
				// the newest photo before the camera opens: a newer one afterwards is the one taken
				g_photoList = j;
				g_newestBefore.clear();
				for (auto it = g_photoList.begin(); it != g_photoList.end(); ++it) {
					if (it->is_object() && it->contains("path")) {
						g_newestBefore = (*it)["path"].get<std::string>();
						break;
					}
				}
				g_waitShot = g_api->Action(g_app, "open_camera", "{}", "shot") == 0;
				if (!g_waitShot && g_detailsFromEditor && g_page != Page::kEditor && g_page != Page::kPhotos) ResumeWriting();  // no camera
			} else if (target == "photos" && j.is_array()) {
				g_photoList = j;
				// back from the camera: the photo taken there joins the entry
				if (g_waitShot) {
					std::string newest;
					for (auto it = g_photoList.begin(); it != g_photoList.end(); ++it) {
						if (it->is_object() && it->contains("path")) {
							newest = (*it)["path"].get<std::string>();
							break;
						}
					}
					if (!newest.empty() && newest != g_newestBefore) {
						g_waitShot = false;
						g_api->SetTimer(g_app, "shot", 0, 0);
						if (Entry* e = Find(g_entry); e && e->photos.size() < kMaxPhotos && std::find(e->photos.begin(), e->photos.end(), newest) == e->photos.end()) {
							e->photos.push_back(newest);
							e->edited = NowMs();
							SaveEntry(*e);
						}
						// back to where the photo belongs: the text being written, else the entry
						if (g_detailsFromEditor) {
							ResumeWriting();
							return 0;
						}
						g_page = Page::kEntry;
						g_anim = "pop";
					}
				}
				if (g_page == Page::kPhotos || g_page == Page::kEntry) Show();
			} else if (target == "questlist" && j.is_array()) {
				g_questList = j;
				if (g_page == Page::kActivity) Show();
			} else if (target.rfind("quest:", 0) == 0 && j.is_array()) {
				// a new entry's tracked quest
				if (Entry* e = Find(target.substr(6)); e && e->quest.empty()) {
					for (const auto& q : j) {
						if (q.is_object() && q.value("tracked", false)) {
							e->quest = q.value("name", std::string{});
							SaveEntry(*e);
							break;
						}
					}
				}
			}
			break;
		}
		default: break;
		}
		return 0;
	}

	void OnMessage(SFSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg || a_msg->type != SFSE::MessagingInterface::kPostLoad) return;
		const auto phone = REX::W32::GetModuleHandleW(L"PhoneTest.dll");
		const auto get = phone ? reinterpret_cast<StarPhone_GetAPI_t>(REX::W32::GetProcAddress(phone, "StarPhone_GetAPI")) : nullptr;
		g_api = get ? get(STARPHONE_API_VERSION) : nullptr;
		if (!g_api || !HasFetch()) {
			REX::WARN("StarPhone Pro Max not found (or too old): StarNote not added");
			g_api = nullptr;
			return;
		}
		if (!HasCapture()) REX::WARN("this StarPhone Pro Max has no TextCapture: entries cannot be typed until it is updated");
		StarPhoneAppDesc d{};
		d.size = sizeof(d);
		d.id = "stevenzsc.starnote";
		d.name_zh = "星记";
		d.name_en = "StarNote";
		d.icon = 0xE70B;  // QuickNote
		d.drain = 0.05f;
		d.on_event = OnEvent;
		d.flags = STARPHONE_APP_HAS_SETTINGS;
		g_app = g_api->RegisterApp(&d);
		REX::INFO("StarNote registered with the phone as app {}", g_app);
		if (g_app >= 0) {
			LoadPrefs();
			LoadLang();
			NameTile();
			Show();
		}
	}
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse);
	if (const auto* msg = SFSE::GetMessagingInterface(); !msg || !msg->RegisterListener(OnMessage)) {
		REX::ERROR("could not register for SFSE messages");
	}
	return true;
}
