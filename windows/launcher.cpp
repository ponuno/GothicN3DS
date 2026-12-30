// Gothic3DS-Baker.exe: a window where the player picks the Gothic folder; then it does everything
// (music too) and puts data.pak, music.pak and speech.pak beside this .exe.
//
// It runs the two command-line tools that lie next to it, and shows what they print:
//   g3ds-bake.exe extract  - the game's music files out of its archives
//   dmrender.exe           - the music to WAV
//   g3ds-bake.exe world    - data.pak (+ music.pak, speech.pak)
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

enum { ID_PATH = 1, ID_BROWSE, ID_MUSIC, ID_GFXPLUS, ID_START, ID_PROGRESS, ID_LOG, ID_STATUS, ID_VOICES, ID_DEBUG, ID_LOD, ID_SIMPLIFY, ID_SIMPLIFY_LARGE, ID_FAR_HQ, ID_TEX256, ID_LIGHTS, ID_NPC_LOD, ID_SUN, ID_OLD_WATER, ID_GRASS_REPORT, ID_GRASS, ID_CLEAR_WATER,
       ID_RECOMMENDED, ID_ADVANCED, ID_GAME, ID_HINT, ID_VOICE_IMA, ID_WATER_GRID, ID_IMPOSTOR, ID_NPC_IMPOSTOR, ID_IMPOSTOR_WORLD, ID_DEPLOY, ID_SD_PATH, ID_SD_BROWSE };
const UINT WM_LOGLINE = WM_APP + 1; // lParam: new std::wstring*
const UINT WM_STATUS = WM_APP + 2;  // lParam: new std::wstring*
const UINT WM_FINISHED = WM_APP + 3; // wParam: 1 ok
// Embedded command-line tools (see windows/baker_tools.rc.in).
enum { IDR_BAKE_EXE = 101, IDR_DMRENDER_EXE = 102, IDR_OG_HOST_EXE = 103 };

HWND gWnd, gPath, gBrowse, gMusic, gGfxPlus, gLod, gSimplify, gSimplifyLarge, gFarHq, gTex256, gLights, gNpcLod, gSun, gOldWater, gClearWater, gGrassReport, gGrass, gVoices, gVoiceIma, gWaterGrid, gDebug, gImpostor, gNpcImpostor, gImpostorWorld, gStart, gProgress, gLog, gStatus;
HWND gGame, gRecommended, gAdvancedButton, gHint, gGameLabel, gDeploy, gSdPath, gSdBrowse;
std::wstring gToolsDir, gOutDir;
bool gHaveCollisionHost = false;
bool gAdvanced = false;
// Every option box with the value the recommended settings give it (filled in wWinMain).
struct OptionBox {
	HWND* box;
	bool recommended;
};
std::vector<OptionBox> gOptions;
// What the player picked, for the worker thread.
struct Choices {
	bool music, gfxPlus, lod, simplify, simplifyLarge, farHq, tex256, lights, npcLod, sun, oldWater, clearWater, grassReport, grass, voices, voiceIma, waterGrid, debug, impostor, npcImpostor, impostorWorld, deploy, sound, video;
	int game;
	bool arch2 = false; // Archolos 2.0: no mod .ini, Data/KM_*.mod, system/Gothic.ini
	std::wstring world; // Archolos start world (from the .ini or Gothic.ini gamePath)
	std::wstring worldStem; // collision cache stem (lower-case world without .ZEN)
};
std::wstring gExeDir; // with a trailing backslash
std::atomic<HANDLE> gChild(nullptr);
std::atomic<bool> gRunning(false), gAbort(false);
std::thread gWorker;
HANDLE gLogFile = INVALID_HANDLE_VALUE;

std::wstring utf8ToWide(const std::string& s) {
	if (s.empty()) return std::wstring();
	int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
	if (n <= 0) n = 0;
	std::wstring w(size_t(n), L'\0');
	if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
	return w;
}

std::wstring shortPath(const std::wstring& p) {
	wchar_t buf[MAX_PATH * 2];
	const DWORD n = GetShortPathNameW(p.c_str(), buf, DWORD(sizeof(buf) / sizeof(buf[0])));
	// (The tools read their arguments in the system's ANSI code page: an 8.3 name has only plain letters.)
	if (n == 0 || n >= sizeof(buf) / sizeof(buf[0])) return p;
	return std::wstring(buf, n);
}

bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// Extra command-line options for the baker from "bake_args.txt" beside this program (one line or several, as typed
// after g3ds-bake: e.g. --probe -843 11 -1080 --ao-extra 500000). Empty if there is no such file.
std::wstring extraArgs(const std::wstring& dir) {
	FILE* f = _wfopen((dir + L"bake_args.txt").c_str(), L"rb");
	if (!f) return L"";
	std::string text;
	char buf[512];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && text.size() < 4096) text.append(buf, n);
	fclose(f);
	for (char& c : text)
		if (c == '\r' || c == '\n' || c == '\t') c = ' ';
	if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
		text.erase(0, 3);
	return text.empty() ? L"" : L" " + utf8ToWide(text);
}

void say(const std::wstring& line) { if (gWnd) PostMessageW(gWnd, WM_LOGLINE, 0, LPARAM(new std::wstring(line))); }
void status(const std::wstring& text) { if (gWnd) PostMessageW(gWnd, WM_STATUS, 0, LPARAM(new std::wstring(text))); }

// Writes one embedded tool beside the cache and reuses it when its size matches.
bool extractResource(int id, const std::wstring& dst) {
	HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
	if (!res) return false;
	const DWORD size = SizeofResource(nullptr, res);
	HGLOBAL h = LoadResource(nullptr, res);
	const void* data = h ? LockResource(h) : nullptr;
	if (!data || size == 0) return false;
	WIN32_FILE_ATTRIBUTE_DATA fad = {};
	if (GetFileAttributesExW(dst.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeHigh == 0 && fad.nFileSizeLow == size)
		return true;
	const std::wstring tmp = dst + L".tmp";
	HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (f == INVALID_HANDLE_VALUE) return false;
	const char* p = static_cast<const char*>(data);
	DWORD left = size;
	bool ok = true;
	while (left > 0) {
		DWORD done = 0;
		const DWORD piece = left > (1u << 20) ? (1u << 20) : left;
		if (!WriteFile(f, p, piece, &done, nullptr) || done != piece) { ok = false; break; }
		p += done;
		left -= done;
	}
	CloseHandle(f);
	if (!ok) { DeleteFileW(tmp.c_str()); return false; }
	if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(tmp.c_str()); return false; }
	return true;
}

bool ensureTools(std::wstring* error) {
	if (!gToolsDir.empty()) return true;
	wchar_t base[MAX_PATH] = {};
	if (!GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH)) {
		if (!GetTempPathW(MAX_PATH, base)) return false;
	}
	std::wstring dir = std::wstring(base) + L"\\Gothic3DS\\Baker\\bin\\";
	CreateDirectoryW((std::wstring(base) + L"\\Gothic3DS").c_str(), nullptr);
	CreateDirectoryW((std::wstring(base) + L"\\Gothic3DS\\Baker").c_str(), nullptr);
	CreateDirectoryW((std::wstring(base) + L"\\Gothic3DS\\Baker\\bin").c_str(), nullptr);
	if (!extractResource(IDR_BAKE_EXE, dir + L"g3ds-bake.exe") ||
	    !extractResource(IDR_DMRENDER_EXE, dir + L"dmrender.exe")) {
		if (error) *error = L"Could not unpack the baker tools into " + dir;
		return false;
	}
	gHaveCollisionHost = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_OG_HOST_EXE), RT_RCDATA) != nullptr;
	if (gHaveCollisionHost && !extractResource(IDR_OG_HOST_EXE, dir + L"g3ds-og-host.exe")) {
		if (error) *error = L"Could not unpack the collision baker into " + dir;
		return false;
	}
	gToolsDir = dir;
	return true;
}

void logRaw(const std::string& bytes) {
	if (gLogFile == INVALID_HANDLE_VALUE) return;
	DWORD done;
	WriteFile(gLogFile, bytes.data(), DWORD(bytes.size()), &done, nullptr);
}

bool anyFile(const std::wstring& dir, const wchar_t* pattern) {
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW((dir + pattern).c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE) return false;
	FindClose(h);
	return true;
}

char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }

bool sameNoCase(const std::string& a, const char* b) {
	const size_t n = std::strlen(b);
	if (a.size() != n) return false;
	for (size_t i = 0; i < n; ++i)
		if (lowerAscii(a[i]) != lowerAscii(b[i])) return false;
	return true;
}

std::string trimmedCopy(const std::string& s) {
	size_t a = 0, b = s.size();
	while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
	while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
	return s.substr(a, b - a);
}

std::string readTextFile(const std::wstring& path) {
	FILE* f = _wfopen(path.c_str(), L"rb");
	if (!f) return std::string();
	std::string text;
	char buf[1024];
	size_t n;
	while (text.size() < (1u << 20) && (n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
	std::fclose(f);
	if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
	    static_cast<unsigned char>(text[2]) == 0xBF)
		text.erase(0, 3);
	return text;
}

// [SECTION] KEY=value of a game .ini (ASCII keys; values such as gamePath are plain ASCII too).
std::string iniValueUtf8(const std::wstring& path, const char* section, const char* key) {
	if (!exists(path)) return std::string();
	const std::string text = readTextFile(path);
	std::string cur;
	size_t pos = 0;
	while (pos <= text.size()) {
		size_t end = text.find_first_of("\r\n", pos);
		if (end == std::string::npos) end = text.size();
		std::string line = trimmedCopy(text.substr(pos, end - pos));
		pos = end + 1;
		if (line.empty() || line[0] == ';' || line[0] == '#') continue;
		if (line.size() >= 2 && line[0] == '/' && line[1] == '/') continue;
		if (line[0] == '[') {
			const size_t close = line.find(']');
			if (close != std::string::npos) cur = trimmedCopy(line.substr(1, close - 1));
			continue;
		}
		if (!sameNoCase(cur, section)) continue;
		const size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		if (!sameNoCase(trimmedCopy(line.substr(0, eq)), key)) continue;
		std::string val = trimmedCopy(line.substr(eq + 1));
		if (val.size() >= 2 && ((val.front() == '"' && val.back() == '"') || (val.front() == '\'' && val.back() == '\'')))
			val = val.substr(1, val.size() - 2);
		return val;
	}
	return std::string();
}

std::string wideToUtf8(const std::wstring& s) {
	if (s.empty()) return std::string();
	const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
	std::string out(size_t(n > 0 ? n : 0), '\0');
	if (n > 0) WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), &out[0], n, nullptr, nullptr);
	return out;
}

// "NewWorld\\Archolos.zen" -> "ARCHOLOS.ZEN"; empty if the value names no world.
std::wstring normalizeWorldName(std::string raw) {
	raw = trimmedCopy(raw);
	const size_t slash = raw.find_last_of("\\/");
	if (slash != std::string::npos) raw = trimmedCopy(raw.substr(slash + 1));
	if (raw.empty()) return std::wstring();
	for (char& c : raw)
		if (c >= 'a' && c <= 'z') c = char(c - 32);
	const bool zen = raw.size() > 4 && raw.compare(raw.size() - 4, 4, ".ZEN") == 0;
	if (!zen) raw += ".ZEN";
	return utf8ToWide(raw);
}

// Archolos 2.0 is an installation with Data/KM_*.mod and no mod .ini (1.2.11 has
// system\TheChroniclesOfMyrtana.ini). It also has no _work folder.
bool isArcholos2(const std::wstring& game) {
	if (exists(game + L"\\system\\TheChroniclesOfMyrtana.ini")) return false;
	return anyFile(game + L"\\Data", L"\\KM_*.mod");
}

std::wstring archolosWorld(const std::wstring& game) {
	std::wstring w;
	const std::wstring oldIni = game + L"\\system\\TheChroniclesOfMyrtana.ini";
	if (exists(oldIni)) w = normalizeWorldName(iniValueUtf8(oldIni, "SETTINGS", "World"));
	if (w.empty()) w = normalizeWorldName(iniValueUtf8(game + L"\\system\\Gothic.ini", "INTERNAL", "gamePath"));
	if (w.empty()) w = normalizeWorldName(iniValueUtf8(game + L"\\system\\Gothic.ini", "SETTINGS", "World"));
	if (w.empty()) w = L"ARCHOLOS_MAINLAND.ZEN";
	return w;
}

std::wstring worldStem(std::wstring world) {
	for (wchar_t& c : world)
		if (c >= L'A' && c <= L'Z') c = wchar_t(c + 32);
	if (world.size() > 4 && world.compare(world.size() - 4, 4, L".zen") == 0) world.resize(world.size() - 4);
	if (world.empty()) world = L"archolos_mainland";
	return world;
}

// speech.pak, speech2.pak ... (the baker may split voices into more than four parts).
void collectSpeechPaks(const std::wstring& dir, std::vector<std::wstring>& out) {
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW((dir + L"speech*.pak").c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE) return;
	do {
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
		std::wstring l;
		for (const wchar_t* p = fd.cFileName; *p; ++p) l += (*p >= L'A' && *p <= L'Z') ? wchar_t(*p + 32) : *p;
		bool ok = l == L"speech.pak";
		if (!ok && l.size() > 10 && l.compare(0, 6, L"speech") == 0 && l.compare(l.size() - 4, 4, L".pak") == 0) {
			ok = true;
			for (size_t i = 6; i + 4 < l.size(); ++i)
				if (l[i] < L'0' || l[i] > L'9') ok = false;
		}
		if (ok) out.push_back(fd.cFileName);
	} while (FindNextFileW(h, &fd));
	FindClose(h);
	std::sort(out.begin(), out.end());
}

bool runQuiet(const std::wstring& cmd) {
	STARTUPINFOW si = {};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESHOWWINDOW;
	si.wShowWindow = SW_HIDE;
	PROCESS_INFORMATION pi = {};
	std::vector<wchar_t> line(cmd.begin(), cmd.end());
	line.push_back(0);
	if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
	WaitForSingleObject(pi.hProcess, INFINITE);
	DWORD code = 1;
	GetExitCodeProcess(pi.hProcess, &code);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return code == 0;
}

void removeTree(const std::wstring& dir);

// Removes the temporary host root: Data is a junction, so remove the link only (never recurse into it).
void removeHostRoot(const std::wstring& root) {
	if (root.empty()) return;
	RemoveDirectoryW((root + L"\\Data").c_str());
	removeTree(root + L"\\system");
	removeTree(root + L"\\_work");
	RemoveDirectoryW(root.c_str());
}

// g3ds-og-host expects a classic install layout (_work/Data/Scripts/_compiled,
// Data and system). Archolos 2.0 has no _work and no mod .ini, so mirror the
// install in a temp root with empty _work folders, system/*.ini and a Data
// junction, then pass -game:Gothic.ini (it has no [FILES] VDF, so all .mod
// archives are mounted; the world comes from -w).
bool prepareArcholos2HostRoot(const std::wstring& game, std::wstring& root, std::wstring* error) {
	auto fail = [&](const wchar_t* msg) {
		removeHostRoot(root);
		if (error) *error = msg;
		return false;
	};
	wchar_t temp[MAX_PATH] = {};
	const DWORD n = GetTempPathW(MAX_PATH, temp);
	if (!n || n >= MAX_PATH) return fail(L"Cannot find the temporary folder for the collision bake.");
	root = std::wstring(temp);
	if (!root.empty() && root.back() != L'\\') root += L'\\';
	root += L"Gothic3DS-host-" + std::to_wstring(GetCurrentProcessId());
	removeHostRoot(root);
	const std::wstring sysDir = root + L"\\system";
	const std::wstring scripts = root + L"\\_work\\Data\\Scripts\\_compiled";
	const std::wstring cutscene = root + L"\\_work\\Data\\Scripts\\content\\CUTSCENE";
	SHCreateDirectoryExW(nullptr, sysDir.c_str(), nullptr);
	SHCreateDirectoryExW(nullptr, scripts.c_str(), nullptr);
	SHCreateDirectoryExW(nullptr, cutscene.c_str(), nullptr);
	if (!exists(scripts) || !exists(cutscene)) return fail(L"Cannot create the temporary folder for the collision bake.");
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW((game + L"\\system\\*.ini").c_str(), &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
			CopyFileW((game + L"\\system\\" + fd.cFileName).c_str(), (sysDir + L"\\" + fd.cFileName).c_str(), FALSE);
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	if (!exists(sysDir + L"\\Gothic.ini")) return fail(L"system\\Gothic.ini was not found in the game folder.");
	const std::wstring link = root + L"\\Data";
	const std::wstring target = game + L"\\Data";
	if (!runQuiet(L"cmd.exe /c mklink /J \"" + link + L"\" \"" + target + L"\"") || !exists(link))
		return fail(L"Cannot link the game's Data folder for the collision bake.");
	return true;
}

void removeTree(const std::wstring& dir) {
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			const std::wstring name = fd.cFileName;
			if (name == L"." || name == L"..") continue;
			const std::wstring full = dir + L"\\" + name;
			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) removeTree(full);
			else {
				SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
				DeleteFileW(full.c_str());
			}
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	RemoveDirectoryW(dir.c_str());
}

// Runs `cmd` with its output into the log window; true if it ended with 0.
bool run(const std::wstring& cmd) {
	SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
	HANDLE rd = nullptr, wr = nullptr;
	if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
	SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
	STARTUPINFOW si = {};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
	si.wShowWindow = SW_HIDE;
	si.hStdOutput = wr;
	si.hStdError = wr;
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	PROCESS_INFORMATION pi = {};
	std::vector<wchar_t> line(cmd.begin(), cmd.end());
	line.push_back(0);
	say(L"> " + cmd);
	const BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
	                               gExeDir.empty() ? nullptr : gExeDir.c_str(), &si, &pi);
	CloseHandle(wr);
	if (!ok) {
		CloseHandle(rd);
		say(L"Could not start the program (error " + std::to_wstring(GetLastError()) + L")");
		return false;
	}
	gChild = pi.hProcess;
	std::string pending;
	char buf[4096];
	DWORD got;
	while (ReadFile(rd, buf, sizeof(buf), &got, nullptr) && got > 0) {
		logRaw(std::string(buf, got));
		pending.append(buf, got);
		size_t cut;
		while ((cut = pending.find_first_of("\r\n")) != std::string::npos) {
			const std::string one = pending.substr(0, cut);
			pending.erase(0, cut + 1);
			if (!one.empty()) say(utf8ToWide(one));
		}
	}
	if (!pending.empty()) say(utf8ToWide(pending));
	CloseHandle(rd);
	WaitForSingleObject(pi.hProcess, INFINITE);
	DWORD code = 1;
	GetExitCodeProcess(pi.hProcess, &code);
	gChild = nullptr;
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return code == 0;
}

bool endsWithNoCase(const std::wstring& s, const std::wstring& tail) {
	if (s.size() < tail.size()) return false;
	for (size_t i = 0; i < tail.size(); ++i) {
		wchar_t a = s[s.size() - tail.size() + i], b = tail[i];
		if (a >= L'A' && a <= L'Z') a = wchar_t(a + 32);
		if (b >= L'A' && b <= L'Z') b = wchar_t(b + 32);
		if (a == L'/') a = L'\\';
		if (b == L'/') b = L'\\';
		if (a != b) return false;
	}
	return true;
}

std::wstring trimPath(std::wstring p) {
	while (!p.empty() && (p.back() == L'\\' || p.back() == L'/' || p.back() == L' ')) p.pop_back();
	return p;
}

std::wstring editText(HWND h);

bool writeBytesFile(const std::wstring& path, const char* data) {
	FILE* f = _wfopen(path.c_str(), L"wb");
	if (!f) return false;
	const size_t n = std::strlen(data);
	const bool ok = std::fwrite(data, 1, n, f) == n;
	std::fclose(f);
	return ok;
}

// Copies the baked archives into <SD>\\3ds\\gothic3ds (or into the chosen
// folder when it already is the game folder on the card).
bool deployToSd(const std::wstring& out, const Choices& c, std::wstring* targetOut) {
	std::wstring sd = trimPath(editText(gSdPath));
	if (sd.empty()) return false;
	std::wstring target = endsWithNoCase(sd, L"gothic3ds") ? sd : sd + L"\\3ds\\gothic3ds";
	*targetOut = target;
	SHCreateDirectoryExW(nullptr, target.c_str(), nullptr);
	if (!exists(target)) return false;
	const std::wstring world = c.game == 2 ? (c.world.empty() ? std::wstring(L"ARCHOLOS_MAINLAND.ZEN") : c.world)
	                                       : std::wstring(L"NEWWORLD.ZEN");
	const std::wstring stem = c.game == 2 ? (c.worldStem.empty() ? std::wstring(L"archolos_mainland") : c.worldStem)
	                                      : std::wstring(L"newworld");
	bool all = true;
	for (const wchar_t* f : {L"data.pak", L"legacy.pak", L"music.pak", L"video.pak", L"bake.log", L"mod.txt", L"world.txt"}) {
		const std::wstring src = out + f;
		if (!exists(src)) continue;
		const std::wstring dst = target + L"\\" + f;
		if (!CopyFileW(src.c_str(), dst.c_str(), FALSE)) {
			say(L"Could not copy " + std::wstring(f) + L" to " + dst);
			all = false;
		} else {
			say(L"Copied to SD: " + dst);
		}
	}
	std::vector<std::wstring> speech;
	collectSpeechPaks(out, speech);
	for (const std::wstring& f : speech) {
		const std::wstring src = out + f;
		const std::wstring dst = target + L"\\" + f;
		if (!CopyFileW(src.c_str(), dst.c_str(), FALSE)) {
			say(L"Could not copy " + f + L" to " + dst);
			all = false;
		} else {
			say(L"Copied to SD: " + dst);
		}
	}
	if (c.game == 0) {
		DeleteFileW((target + L"\\mod.txt").c_str());
		DeleteFileW((target + L"\\world.txt").c_str());
	} else if (c.game == 1) {
		DeleteFileW((target + L"\\mod.txt").c_str());
		DeleteFileW((target + L"\\world.txt").c_str());
	}
	if (c.game > 0) {
		const std::wstring srcDir = out + L"collision\\";
		const std::wstring dstDir = target + L"\\collision";
		CreateDirectoryW(dstDir.c_str(), nullptr);
		for (const std::wstring& f : {stem + L".col", stem + L".vbs", stem + L".wp", world}) {
			const std::wstring src = srcDir + f;
			if (!exists(src)) continue;
			const std::wstring dst = dstDir + L"\\" + f;
			if (!CopyFileW(src.c_str(), dst.c_str(), FALSE)) {
				say(L"Could not copy collision\\" + f + L" to " + dst);
				all = false;
			} else {
				say(L"Copied to SD: " + dst);
			}
		}
	}
	return all;
}

bool pipeline(std::wstring game, Choices c) {
	const bool music = c.music, gfxPlus = c.gfxPlus, lod = c.lod, simplify = c.simplify, simplifyLarge = c.simplifyLarge, farHq = c.farHq, tex256 = c.tex256, lights = c.lights, npcLod = c.npcLod, sun = c.sun,
	           oldWater = c.oldWater, clearWater = c.clearWater, grassReport = c.grassReport, grass = c.grass, voices = c.voices, voiceIma = c.voiceIma, waterGrid = c.waterGrid, debug = c.debug, impostor = c.impostor, npcImpostor = c.npcImpostor,
	           impostorWorld = c.impostorWorld;
	status(L"Unpacking the baker tools...");
	std::wstring toolErr;
	if (!ensureTools(&toolErr)) {
		say(toolErr);
		status(L"Failed: could not unpack the embedded baker tools.");
		if (gWnd) PostMessageW(gWnd, WM_FINISHED, 0, 0);
		return false;
	}
	say(L"Tools unpacked to " + gToolsDir);
	const std::wstring toolsShort = shortPath(gToolsDir);
	const std::wstring bake = L"\"" + toolsShort + L"g3ds-bake.exe\"";
	const std::wstring render = L"\"" + toolsShort + L"dmrender.exe\"";
	const std::wstring out = gOutDir.empty() ? gExeDir : gOutDir; // everything lands beside the program
	const std::wstring outShort = shortPath(out);
	const std::wstring gameShort = shortPath(game);
	const std::wstring musicSrc = out + L"_music_src", wavs = out + L"_music_wavs";
	// Archolos 2.0 has no TheChroniclesOfMyrtana.ini: all Data/KM_*.mod are mounted (--mod-all).
	const std::wstring modArg = c.game == 2 ? (c.arch2 ? L" --mod-all" : L" --mod TheChroniclesOfMyrtana") : L"";
	const std::wstring archWorld = c.world.empty() ? std::wstring(L"ARCHOLOS_MAINLAND.ZEN") : c.world;
	const std::wstring archStem = c.worldStem.empty() ? std::wstring(L"archolos_mainland") : c.worldStem;
	bool ok = true;
	bool haveMusic = false;
	if (music) {
		status(L"Music: extracting the files from the game archives...");
		CreateDirectoryW(musicSrc.c_str(), nullptr);
		CreateDirectoryW(wavs.c_str(), nullptr);
		if (run(bake + L" extract --game \"" + gameShort + L"\"" + modArg + L" -o \"" + shortPath(musicSrc) + L"\"") && !gAbort) {
			status(L"Music: rendering to WAV (the longest step, 10-30 minutes)...");
			if (!run(render + L" \"" + shortPath(musicSrc) + L"\" \"" + shortPath(wavs) + L"\"") && !gAbort)
				say(L"Music rendering failed, continuing without music.");
			// Music shipped directly as Ogg Vorbis (.ogg/.oga, Archolos 2.0) needs no dmrender: keep those files beside the renders.
			run(bake + L" extract --game \"" + gameShort + L"\"" + modArg + L" --ext ogg,oga -o \"" + shortPath(wavs) + L"\"");
			haveMusic = anyFile(wavs, L"\\*.wav") || anyFile(wavs, L"\\*.ogg") || anyFile(wavs, L"\\*.oga");
		} else if (!gAbort) {
			say(L"No music files found, continuing without music.");
		}
	}
	if (!gAbort) {
		status(L"Unpacking the game archives into data.pak (VFS)...");
		if (!run(bake + L" vfs --game \"" + gameShort + L"\" -o \"" + outShort + L"data.pak\"") && !gAbort)
			ok = false;
	}
	if (ok && !gAbort) {
		status(L"Baking everything into legacy.pak (world, models, textures, sounds, voices, videos)... a few minutes, the window may look idle.");
		std::wstring cmd = bake + L" world --game \"" + gameShort + L"\"" + modArg +
		                   L" -o \"" + outShort + L"legacy.pak\" --no-script-check";
		// Archolos 2.0: the start world comes from Gothic.ini ([INTERNAL] gamePath) or the default.
		if (c.game == 2 && c.arch2) cmd += L" --zen \"" + archWorld + L"\"";
		if (haveMusic) cmd += L" --music-dir \"" + shortPath(wavs) + L"\"";
		// Graphics+ in the data: corner shading, swaying plants, far layer and visibility table (switched on in the game's menu, Graphics -> Graphics+).
		// Swaying plants are always baked (the game's menu switches them on: Graphics+ -> Foliage sway), costing about 10 % more vertices.
		cmd += L" --wind";
		if (gfxPlus) cmd += L" --ao low --far-lod --vis";
		// A finer far view (Graphics+ -> Far layer): more triangles and finer cells, about 2.5 times the memory of the default.
		// Sharper textures: the longest edge 256 instead of 128 (about 4 times the texture memory and a bigger legacy.pak).
		if (tex256) cmd += L" --max-tex 256";
		if (lights) cmd += L" --lights";
		// The sun's shadow on the ground: a 4-bit mask per grid cell (menu: Graphics+ -> Sun shadows), no extra triangles.
		if (sun) cmd += L" --sun-shadow";
		if (grass) cmd += L" --grass"; // (the new grass: in the game's menu Graphics+ -> Grass, off until chosen)
		// The game's own water texture instead of the one made by the baker (wind ripples).
		if (oldWater) cmd += L" --water-texture original";
		// Clearer water: the bottom and the shore show through the baker's water (no effect on the game's own texture).
		else if (clearWater) cmd += L" --water-clear";
		// For the grass tests: where new grass could grow (grass_<world>.txt, grass_<world>.png beside the program).
		if (grassReport) cmd += L" --grass-report \"" + outShort + L".\""; // (".": a backslash before the quote would escape it)
		// A coarse body for each character, shown far away and swapped for the full one when near.
		if (npcLod) cmd += L" --npc-lod";
		if (gfxPlus && farHq) cmd += L" --far-tris 200 --far-cell 2";
		// Simplified stand-ins for far chunks (menu: Graphics+ -> Far geometry): about half the triangles there.
		if (lod) cmd += L" --lod";
		// 2D far LOD for large objects (trees, bushes, ships): crossed cut-out quads with a baked texture.
		if (impostor) cmd += L" --impostor";
		if (impostorWorld) cmd += L" --impostor-world";
		if (npcImpostor) cmd += L" --npc-impostor";
		if (simplify || simplifyLarge) cmd += L" --simplify";
		// A second, harder pass over the large objects (the heaviest ones in the busiest scenes).
		if (simplifyLarge) cmd += L" --simplify-ratio-large 0.4";
		if (!c.sound) cmd += L" --no-sound";
		if (!c.video) cmd += L" --no-video";
		if (!voices) cmd += L" --no-voices";
		// The voices as IMA ADPCM: a quarter the size of the recordings' 16-bit samples (the game plays both).
		else if (voiceIma) cmd += L" --voice-codec ima";
		// The water cut along the shores into a 2 m grid: waves lift it, the shore is coloured by depth (the recommended setting for Gothic 1).
		if (waterGrid) cmd += L" --water-grid 2";
		if (debug) cmd += L" --debug-report \"" + outShort + L"bake_debug.txt\"";
		const std::wstring extra = extraArgs(gExeDir);
		if (!extra.empty()) {
			say(L"Extra options from bake_args.txt:" + extra);
			cmd += extra;
		}
		ok = run(cmd);
	}
	if (ok && !gAbort && c.game > 0) {
		status(L"Baking collision caches (.col/.vbs/.wp) for the world...");
		if (!gHaveCollisionHost) {
			say(L"This Gothic3DS-Baker.exe was built without g3ds-og-host.exe; collision caches for Gothic II / Archolos are unavailable.");
			ok = false;
		} else {
			const std::wstring worldName = c.game == 2 ? archWorld : std::wstring(L"NEWWORLD.ZEN");
			const std::wstring stem = c.game == 2 ? archStem : std::wstring(L"newworld");
			const std::wstring collDir = out + L"collision\\";
			CreateDirectoryW(collDir.c_str(), nullptr);
			const std::wstring col = collDir + stem + L".col";
			const std::wstring vbs = collDir + stem + L".vbs";
			const std::wstring wp = collDir + stem + L".wp";
			DeleteFileW(col.c_str());
			DeleteFileW(vbs.c_str());
			DeleteFileW(wp.c_str());
			const std::wstring colShort = shortPath(col), vbsShort = shortPath(vbs), wpShort = shortPath(wp);
			const std::wstring rawZen = collDir + worldName;
			DeleteFileW(rawZen.c_str());
			const std::wstring rawZenShort = shortPath(rawZen);
			SetEnvironmentVariableW(L"G3DS_OG_BAKE_COLLISION", colShort.c_str());
			SetEnvironmentVariableW(L"G3DS_OG_VERIFY_COLLISION", L"1");
			SetEnvironmentVariableW(L"G3DS_OG_BAKE_VOB_COLLISION", vbsShort.c_str());
			SetEnvironmentVariableW(L"G3DS_OG_BAKE_WAYPOINTS", wpShort.c_str());
			SetEnvironmentVariableW(L"G3DS_OG_COLLISION_CACHE", colShort.c_str());
			// The same host pass also saves the binary world ZEN for the fast raw override.
			SetEnvironmentVariableW(L"G3DS_OG_CONVERT_WORLD_BINARY", rawZenShort.c_str());
			const std::wstring host = L"\"" + toolsShort + L"g3ds-og-host.exe\"";
			const std::wstring hostPng = collDir + L"_host.png";
			std::wstring hostRoot;
			std::wstring hcmd;
			bool canRunHost = true;
			if (c.game == 2 && c.arch2) {
				// Archolos 2.0 has no _work and no mod .ini: give the host a temp
				// root with those folders, system/*.ini and Data linked, and
				// select Gothic.ini so all Data/KM_*.mod archives are mounted.
				std::wstring err;
				if (!prepareArcholos2HostRoot(game, hostRoot, &err)) {
					say(err);
					canRunHost = false;
				} else {
					hcmd = host + L" -g \"" + shortPath(hostRoot) + L"\" -game:Gothic.ini -w \"" + worldName + L"\"";
				}
			} else {
				hcmd = host + L" -g \"" + gameShort + L"\"";
				if (c.game == 2) hcmd += L" -game:TheChroniclesOfMyrtana.ini";
				hcmd += L" -w \"" + worldName + L"\"";
			}
			hcmd += L" --frames 1 --out \"" + shortPath(hostPng) + L"\"";
			const bool hostOk = canRunHost && run(hcmd);
			removeHostRoot(hostRoot);
			for (const wchar_t* env : {L"G3DS_OG_BAKE_COLLISION", L"G3DS_OG_VERIFY_COLLISION",
			                           L"G3DS_OG_BAKE_VOB_COLLISION", L"G3DS_OG_BAKE_WAYPOINTS", L"G3DS_OG_COLLISION_CACHE",
			                           L"G3DS_OG_CONVERT_WORLD_BINARY"})
				SetEnvironmentVariableW(env, nullptr);
			DeleteFileW(hostPng.c_str());
			if (!hostOk || !exists(col) || !exists(vbs) || !exists(wp)) {
				say(L"Collision cache bake failed (see the log above).");
				ok = false;
			} else {
				say(L"Collision caches written to " + collDir);
				if (!exists(rawZen))
					say(L"Warning: the binary raw world ZEN was not written (the runtime will read it from the archives)");
			}
		}
	}
	if (c.game == 2) {
		// 2.0 has no mod .ini: Gothic.ini has no [FILES] VDF, so OpenGothic mounts
		// every Data/*.mod archive; world.txt picks the starting world.
		const char* modName = c.arch2 ? "Gothic.ini\r\n" : "TheChroniclesOfMyrtana.ini\r\n";
		const std::string worldText = wideToUtf8(archWorld) + "\r\n";
		if (!writeBytesFile(out + L"mod.txt", modName) || !writeBytesFile(out + L"world.txt", worldText.c_str()))
			say(L"Warning: could not write mod.txt / world.txt next to the baked files.");
	} else {
		DeleteFileW((out + L"mod.txt").c_str());
		DeleteFileW((out + L"world.txt").c_str());
	}
	// (The temporary music files are big and useless afterwards.)
	removeTree(musicSrc);
	removeTree(wavs);
	if (gAbort) {
		if (gWnd) PostMessageW(gWnd, WM_FINISHED, 0, 0);
		return false;
	}
	if (ok) {
		std::wstring made;
		for (const wchar_t* f : {L"data.pak", L"legacy.pak", L"music.pak", L"video.pak", L"mod.txt", L"world.txt",
		                         L"bake_debug.txt"})
			if (exists(out + f)) made += std::wstring(L"\r\n  ") + f;
		std::vector<std::wstring> speech;
		collectSpeechPaks(out, speech);
		for (const std::wstring& f : speech) made += std::wstring(L"\r\n  ") + f;
		if (c.game > 0) made += L"\r\n  collision\\(world .col/.vbs/.wp + raw ZEN)";
		if (grassReport && anyFile(out, L"grass_*.png")) made += L"\r\n  grass_<world>.txt, grass_<world>.png, grass_<world>_mask.png";
		say(L"Done. Created:" + made);
		std::wstring where = L"Done! The files are next to this program.";
		if (c.deploy) {
			status(L"Copying the finished files to the SD card...");
			std::wstring target;
			if (deployToSd(out, c, &target)) where = L"Done! The files are next to this program and copied to " + target;
			else where = L"Done! The files are next to this program, but copying to the SD card failed (see the log).";
		}
		status(where);
	} else {
		status(L"Failed. See the log below and bake.log next to this program.");
	}
	if (gWnd) PostMessageW(gWnd, WM_FINISHED, ok ? 1 : 0, 0);
	return ok;
}

void appendLog(const std::wstring& line) {
	std::wstring text = line + L"\r\n";
	SendMessageW(gLog, EM_SETSEL, WPARAM(-1), LPARAM(-1));
	SendMessageW(gLog, EM_REPLACESEL, FALSE, LPARAM(text.c_str()));
}

std::wstring browseForFolder() {
	std::wstring result;
	BROWSEINFOW bi = {};
	bi.hwndOwner = gWnd;
	bi.lpszTitle = L"Select the game folder (the one with Data; older games also have _work)";
	bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
	LPITEMIDLIST id = SHBrowseForFolderW(&bi);
	if (id) {
		wchar_t path[MAX_PATH * 2];
		if (SHGetPathFromIDListW(id, path)) result = path;
		CoTaskMemFree(id);
	}
	return result;
}

std::wstring browseForSendFolder() {
	std::wstring result;
	BROWSEINFOW bi = {};
	bi.hwndOwner = gWnd;
	bi.lpszTitle = L"Select the SD card root folder (for example H:\\)";
	bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
	LPITEMIDLIST id = SHBrowseForFolderW(&bi);
	if (id) {
		wchar_t path[MAX_PATH * 2];
		if (SHGetPathFromIDListW(id, path)) result = path;
		CoTaskMemFree(id);
	}
	return result;
}

std::wstring guessGame(int game) {
	const wchar_t* g1[] = {L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Gothic", L"C:\\Program Files\\Steam\\steamapps\\common\\Gothic",
	                       L"C:\\GOG Games\\Gothic", L"C:\\Program Files (x86)\\GOG Galaxy\\Games\\Gothic", L"C:\\Program Files (x86)\\JoWooD\\Gothic",
	                       L"D:\\SteamLibrary\\steamapps\\common\\Gothic", L"D:\\Games\\Gothic"};
	const wchar_t* g2[] = {L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Gothic II", L"C:\\Program Files\\Steam\\steamapps\\common\\Gothic II",
	                       L"C:\\GOG Games\\Gothic 2 Gold", L"C:\\GOG Games\\Gothic II", L"D:\\SteamLibrary\\steamapps\\common\\Gothic II"};
	const wchar_t* arch[] = {L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\TheChroniclesOfMyrtana",
	                         L"C:\\Program Files\\Steam\\steamapps\\common\\TheChroniclesOfMyrtana",
	                         L"D:\\SteamLibrary\\steamapps\\common\\TheChroniclesOfMyrtana"};
	const wchar_t* const* list = game == 2 ? arch : (game == 1 ? g2 : g1);
	const size_t n = game == 2 ? sizeof(arch) / sizeof(arch[0]) : (game == 1 ? sizeof(g2) / sizeof(g2[0]) : sizeof(g1) / sizeof(g1[0]));
	for (size_t i = 0; i < n; ++i)
		if (exists(std::wstring(list[i]) + L"\\Data")) return list[i];
	return L"";
}

std::wstring guessSd() {
	for (wchar_t d = L'D'; d <= L'Z'; ++d) {
		std::wstring root;
		root.push_back(d);
		root += L":\\";
		if (exists(root + L"Nintendo 3DS") || exists(root + L"3ds")) return root;
	}
	return L"";
}

int selectedGame() {
	const LRESULT i = SendMessageW(gGame, CB_GETCURSEL, 0, 0);
	return i < 0 ? 0 : int(i);
}

std::wstring editText(HWND h) {
	const int n = GetWindowTextLengthW(h);
	std::wstring s(size_t(n) + 1, L'\0');
	GetWindowTextW(h, &s[0], n + 1);
	s.resize(size_t(n));
	return s;
}

void setAllEnabled(bool on) {
	EnableWindow(gStart, on);
	EnableWindow(gBrowse, on);
	EnableWindow(gPath, on);
	EnableWindow(gGame, on);
	EnableWindow(gRecommended, on);
	EnableWindow(gDeploy, on);
	EnableWindow(gSdPath, on);
	EnableWindow(gSdBrowse, on);
	for (const OptionBox& o : gOptions) EnableWindow(*o.box, on);
}

bool checked(HWND h) { return SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED; }

void setHint(bool recommended) {
	SetWindowTextW(gHint, recommended ? L"Recommended settings for Gothic are selected. Everything can be changed in Advanced settings."
	                                  : L"Custom settings. \"Recommended settings\" puts the best ones back.");
}

// Puts every option to its recommended value and points the baker at the Gothic folder if it can be found.
void applyRecommended() {
	for (const OptionBox& o : gOptions) SendMessageW(*o.box, BM_SETCHECK, o.recommended ? BST_CHECKED : BST_UNCHECKED, 0);
	SendMessageW(gGame, CB_SETCURSEL, 0, 0);
	std::wstring game = editText(gPath);
	if (game.empty() || !exists(game + L"\\Data")) {
		const std::wstring found = guessGame(0);
		if (!found.empty()) SetWindowTextW(gPath, found.c_str());
		else MessageBoxW(gWnd, L"The game was not found in the usual places. Press Browse and select the folder where it is installed (it contains Data; older games also have _work).", L"Gothic 3DS", MB_OK | MB_ICONINFORMATION);
	}
	setHint(true);
}

// The window's height follows the advanced settings: shown, they push the progress bar and the log down.
void layout() {
	const int kPanelTop = 194, kPanelHeight = 12 * 22 + 8;
	for (const OptionBox& o : gOptions) ShowWindow(*o.box, gAdvanced ? SW_SHOW : SW_HIDE);
	SetWindowTextW(gAdvancedButton, gAdvanced ? L"Hide advanced settings" : L"Advanced settings...");
	const int y = kPanelTop + (gAdvanced ? kPanelHeight : 0);
	SetWindowPos(gProgress, nullptr, 12, y, 688, 14, SWP_NOZORDER);
	SetWindowPos(gStatus, nullptr, 12, y + 20, 688, 18, SWP_NOZORDER);
	SetWindowPos(gLog, nullptr, 12, y + 42, 688, 250, SWP_NOZORDER);
	RECT r = {0, 0, 712, y + 42 + 250 + 12};
	AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
	SetWindowPos(gWnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
}

void startPressed() {
	if (gRunning) return;
	std::wstring game = editText(gPath);
	while (!game.empty() && (game.back() == L'\\' || game.back() == L'/' || game.back() == L' ')) game.pop_back();
	if (game.empty() || !exists(game + L"\\Data")) {
		MessageBoxW(gWnd, L"This folder has no Data subfolder. Select the folder where the game is installed (it contains Data; older games also have _work).", L"Gothic 3DS",
		            MB_OK | MB_ICONWARNING);
		return;
	}
	const int gameKind = selectedGame();
	if (gameKind == 2 && !exists(game + L"\\system\\TheChroniclesOfMyrtana.ini") && !isArcholos2(game)) {
		MessageBoxW(gWnd, L"The Chronicles of Myrtana was not found in this folder (no system\\TheChroniclesOfMyrtana.ini and no Data\\KM_*.mod).", L"Gothic 3DS", MB_OK | MB_ICONWARNING);
		return;
	}
	Choices c = {};
	c.game = gameKind;
	if (gameKind == 2) {
		c.arch2 = isArcholos2(game);
		c.world = archolosWorld(game);
		c.worldStem = worldStem(c.world);
	}
	c.music = checked(gMusic);
	c.gfxPlus = checked(gGfxPlus);
	c.lod = checked(gLod);
	c.simplify = checked(gSimplify);
	c.simplifyLarge = checked(gSimplifyLarge);
	c.farHq = checked(gFarHq);
	c.tex256 = checked(gTex256);
	c.lights = checked(gLights);
	c.npcLod = checked(gNpcLod);
	c.sun = checked(gSun);
	c.oldWater = checked(gOldWater);
	c.clearWater = checked(gClearWater);
	c.grassReport = checked(gGrassReport);
	c.grass = checked(gGrass);
	c.voices = checked(gVoices);
	c.voiceIma = checked(gVoiceIma);
	c.waterGrid = checked(gWaterGrid);
	c.debug = checked(gDebug);
	c.impostor = checked(gImpostor);
	c.npcImpostor = checked(gNpcImpostor);
	c.impostorWorld = checked(gImpostorWorld);
	c.deploy = checked(gDeploy);
	c.sound = true;
	c.video = true;
	if (gWorker.joinable()) gWorker.join();
	if (gLogFile != INVALID_HANDLE_VALUE) CloseHandle(gLogFile);
	gLogFile = CreateFileW((gExeDir + L"bake.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	SetWindowTextW(gLog, L"");
	gAbort = false;
	gRunning = true;
	setAllEnabled(false);
	SendMessageW(gProgress, PBM_SETMARQUEE, TRUE, 40);
	gWorker = std::thread(pipeline, game, c);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
	switch (m) {
	case WM_COMMAND: {
		const int id = LOWORD(w), code = HIWORD(w);
		if (id == ID_BROWSE) {
			const std::wstring p = browseForFolder();
			if (!p.empty()) SetWindowTextW(gPath, p.c_str());
		} else if (id == ID_SD_BROWSE) {
			const std::wstring p = browseForSendFolder();
			if (!p.empty()) SetWindowTextW(gSdPath, p.c_str());
		} else if (id == ID_START) {
			startPressed();
		} else if (id == ID_RECOMMENDED) {
			applyRecommended();
		} else if (id == ID_ADVANCED) {
			gAdvanced = !gAdvanced;
			layout();
		} else if (id == ID_GAME && code == CBN_SELCHANGE) {
			const std::wstring found = guessGame(selectedGame());
			std::wstring cur = editText(gPath);
			if (!found.empty() && (cur.empty() || !exists(cur + L"\\Data"))) SetWindowTextW(gPath, found.c_str());
		} else if (code == BN_CLICKED) {
			for (const OptionBox& o : gOptions)
				if (GetDlgCtrlID(*o.box) == id) {
					bool all = true;
					for (const OptionBox& p : gOptions) all = all && checked(*p.box) == p.recommended;
					setHint(all);
				}
		}
		return 0;
	}
	case WM_LOGLINE: {
		std::wstring* s = reinterpret_cast<std::wstring*>(l);
		appendLog(*s);
		delete s;
		return 0;
	}
	case WM_STATUS: {
		std::wstring* s = reinterpret_cast<std::wstring*>(l);
		SetWindowTextW(gStatus, s->c_str());
		delete s;
		return 0;
	}
	case WM_FINISHED:
		gRunning = false;
		SendMessageW(gProgress, PBM_SETMARQUEE, FALSE, 0);
		setAllEnabled(true);
		if (w) MessageBoxW(h, L"Done! data.pak, legacy.pak (and music.pak, speech.pak, video.pak) are next to this program.\r\nCopy them to the SD card, folder 3ds\\gothic3ds\\", L"Gothic 3DS", MB_OK | MB_ICONINFORMATION);
		return 0;
	case WM_CLOSE:
		if (gRunning && MessageBoxW(h, L"Baking is still running. Cancel it?", L"Gothic 3DS", MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
		gAbort = true;
		if (HANDLE c = gChild.load()) TerminateProcess(c, 1);
		DestroyWindow(h);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(h, m, w, l);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
	{
		wchar_t exe[MAX_PATH * 2] = {};
		GetModuleFileNameW(nullptr, exe, DWORD(sizeof(exe) / sizeof(exe[0])));
		gExeDir = exe;
		const size_t slash = gExeDir.find_last_of(L'\\');
		if (slash != std::wstring::npos) gExeDir.resize(slash + 1);
	}
	{
		int argc = 0;
		LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
		const bool unpackOnly = argv && argc == 2 && _wcsicmp(argv[1], L"--unpack-tools") == 0;
		const bool cliBake = argv && argc >= 4 && _wcsicmp(argv[1], L"--bake-cli") == 0;
		if (cliBake) {
			const std::wstring game = argv[2];
			std::wstring out = argv[3];
			while (!out.empty() && (out.back() == L'\\' || out.back() == L'/')) out.pop_back();
			out += L"\\";
			const int kind = argc >= 5 ? _wtoi(argv[4]) : 0;
			const bool quick = argc >= 6 && _wcsicmp(argv[5], L"quick") == 0;
			LocalFree(argv);
			SHCreateDirectoryExW(nullptr, out.c_str(), nullptr);
			gOutDir = out;
			gLogFile = CreateFileW((out + L"bake.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
			                        FILE_ATTRIBUTE_NORMAL, nullptr);
			Choices c = {};
			c.game = kind;
			if (kind == 2) {
				c.arch2 = isArcholos2(game);
				c.world = archolosWorld(game);
				c.worldStem = worldStem(c.world);
			}
			c.music = !quick;
			c.voices = !quick;
			c.voiceIma = true;
			c.gfxPlus = !quick;
			c.farHq = !quick;
			c.tex256 = !quick;
			c.lights = !quick;
			c.npcLod = !quick;
			c.sun = !quick;
			c.waterGrid = !quick;
			c.clearWater = !quick;
			c.grass = !quick;
			c.impostor = !quick;
			c.npcImpostor = !quick;
			c.impostorWorld = !quick;
			c.sound = !quick;
			c.video = !quick;
			const bool ok = pipeline(game, c);
			if (gLogFile != INVALID_HANDLE_VALUE) CloseHandle(gLogFile);
			return ok ? 0 : 1;
		}
		if (argv) LocalFree(argv);
		if (unpackOnly) {
			std::wstring err;
			return ensureTools(&err) ? 0 : 1;
		}
	}
	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_PROGRESS_CLASS};
	InitCommonControlsEx(&icc);
	wchar_t exe[MAX_PATH * 2];
	GetModuleFileNameW(nullptr, exe, DWORD(sizeof(exe) / sizeof(exe[0])));
	gExeDir = exe;
	gExeDir.resize(gExeDir.find_last_of(L'\\') + 1);

	WNDCLASSW wc = {};
	wc.lpfnWndProc = proc;
	wc.hInstance = inst;
	wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
	wc.lpszClassName = L"G3dsBaker";
	RegisterClassW(&wc);
	gWnd = CreateWindowExW(0, wc.lpszClassName, L"Gothic 3DS: all-in-one baker", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
	                       CW_USEDEFAULT, CW_USEDEFAULT, 720, 520, nullptr, nullptr, inst, nullptr);
	const HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
	const auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0) {
		HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, gWnd, reinterpret_cast<HMENU>(INT_PTR(id)), inst, nullptr);
		SendMessageW(c, WM_SETFONT, WPARAM(font), TRUE);
		return c;
	};
	// The game, its folder, output/copy options and the buttons.
	gGameLabel = make(L"STATIC", L"Game:", 0, 12, 14, 44, 18, 0);
	gGame = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 58, 10, 300, 120, ID_GAME);
	SendMessageW(gGame, CB_ADDSTRING, 0, LPARAM(L"Gothic"));
	SendMessageW(gGame, CB_ADDSTRING, 0, LPARAM(L"Gothic II"));
	SendMessageW(gGame, CB_ADDSTRING, 0, LPARAM(L"Archolos: Chronicles of Myrtana"));
	SendMessageW(gGame, CB_SETCURSEL, 0, 0);
	make(L"STATIC", L"Game folder (the one with Data; older games also have _work):", 0, 12, 42, 680, 18, 0);
	gPath = make(L"EDIT", guessGame(0).c_str(), ES_AUTOHSCROLL, 12, 62, 590, 24, ID_PATH, WS_EX_CLIENTEDGE);
	gBrowse = make(L"BUTTON", L"Browse...", BS_PUSHBUTTON, 610, 61, 90, 26, ID_BROWSE);
	gRecommended = make(L"BUTTON", L"Recommended settings", BS_PUSHBUTTON, 12, 98, 190, 28, ID_RECOMMENDED);
	gAdvancedButton = make(L"BUTTON", L"Advanced settings...", BS_PUSHBUTTON, 210, 98, 190, 28, ID_ADVANCED);
	gStart = make(L"BUTTON", L"Bake everything", BS_DEFPUSHBUTTON, 610, 98, 90, 28, ID_START);
	gHint = make(L"STATIC", L"", 0, 12, 134, 688, 18, ID_HINT);
	gDeploy = make(L"BUTTON", L"Copy finished files to SD card", BS_AUTOCHECKBOX, 12, 156, 230, 22, ID_DEPLOY);
	SendMessageW(gDeploy, BM_SETCHECK, BST_UNCHECKED, 0);
	gSdPath = make(L"EDIT", guessSd().c_str(), ES_AUTOHSCROLL, 248, 155, 350, 24, ID_SD_PATH, WS_EX_CLIENTEDGE);
	gSdBrowse = make(L"BUTTON", L"Browse...", BS_PUSHBUTTON, 610, 154, 90, 26, ID_SD_BROWSE);

	// The advanced settings: two columns, hidden until asked for. The values are the recommended ones.
	const int kLeft = 12, kRight = 362, kWidth = 340, kTop = 194, kRow = 22;
	int row[2] = {0, 0};
	const auto option = [&](HWND& box, int column, const wchar_t* text, int id, bool recommended) {
		box = make(L"BUTTON", text, BS_AUTOCHECKBOX, column ? kRight : kLeft, kTop + kRow * row[column]++, kWidth, kRow, id);
		SendMessageW(box, BM_SETCHECK, recommended ? BST_CHECKED : BST_UNCHECKED, 0);
		gOptions.push_back({&box, recommended});
	};
	option(gMusic, 0, L"Music (10-30 minutes more)", ID_MUSIC, true);
	option(gVoices, 0, L"Voices (speech.pak)", ID_VOICES, true);
	option(gVoiceIma, 0, L"Compact voices: IMA ADPCM, a quarter the size", ID_VOICE_IMA, true);
	option(gGfxPlus, 0, L"Graphics+: shading, far layer, visibility", ID_GFXPLUS, true);
	option(gFarHq, 0, L"Finer far view (needs Graphics+; ~2.5x memory)", ID_FAR_HQ, true);
	option(gTex256, 0, L"Sharper textures: 256 px (bigger data.pak)", ID_TEX256, true);
	option(gLights, 0, L"Baked light from torches and fires", ID_LIGHTS, true);
	option(gNpcLod, 0, L"Simplified far characters (coarse body)", ID_NPC_LOD, true);
	option(gSun, 0, L"Sun shadows on the ground", ID_SUN, true);
	option(gWaterGrid, 1, L"Finer water: waves, shore colour (water grid 2)", ID_WATER_GRID, true);
	option(gClearWater, 1, L"Clearer water: see the bottom and the shore", ID_CLEAR_WATER, true);
	option(gOldWater, 1, L"Original water texture, not the baker's ripples", ID_OLD_WATER, false);
	option(gGrass, 1, L"New grass on the meadows (about 2.5 MB)", ID_GRASS, true);
	option(gLod, 1, L"Simplified far geometry (+10% size)", ID_LOD, false);
	option(gSimplify, 1, L"Simplify all geometry (faster, less detail)", ID_SIMPLIFY, false);
	option(gSimplifyLarge, 1, L"Large objects simplified harder", ID_SIMPLIFY_LARGE, false);
	option(gGrassReport, 1, L"Grass report for testing (grass_<world>.txt)", ID_GRASS_REPORT, false);
	option(gDebug, 1, L"Debug report (bake_debug.txt)", ID_DEBUG, false);
	option(gImpostor, 1, L"2D far objects: trees, bushes, ships (--impostor)", ID_IMPOSTOR, true);
	option(gNpcImpostor, 1, L"2D far characters (--npc-impostor)", ID_NPC_IMPOSTOR, true);
	option(gImpostorWorld, 1, L"2D far buildings/terrain (--impostor-world)", ID_IMPOSTOR_WORLD, true);

	gProgress = make(PROGRESS_CLASSW, L"", PBS_MARQUEE, 12, 194, 688, 14, ID_PROGRESS);
	gStatus = make(L"STATIC", L"Select the folder and press \"Bake everything\". The files will appear next to this program.", 0, 12, 214, 688, 18, ID_STATUS);
	gLog = make(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, 12, 236, 688, 250, ID_LOG, WS_EX_CLIENTEDGE);
	SendMessageW(gLog, EM_SETLIMITTEXT, 0x7FFFFFF, 0);
	setHint(true);
	layout();

	ShowWindow(gWnd, show);
	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (gWorker.joinable()) gWorker.join();
	return 0;
}
