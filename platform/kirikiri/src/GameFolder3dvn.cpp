// 3DVN: a Windows KiriKiri 2 game folder as it is installed (Steam / retail), started as its
// .exe would start it. (From the KiriKiri drop-in AppImage, krkr-dropin, which is derived from
// 3DVN: same author; patches/krkrsdl2-gamefolder.patch calls these.)
//
//  - the game's entry, when the engine is given a folder without startup.tjs: its data.xp3,
//    else a data/ folder, else the game's .exe with the XP3 archive appended
//    (TVP3dvnProjectEntry; 3DVN's game list hands the engine data.xp3 itself)
//  - the game's configuration file, <exe>.cf next to the .exe (krconfig writes it: datapath=,
//    debugwin= ...), read as KiriKiri 2 on Windows reads it (TVP3dvnReadCf)
//  - the save folder, "datapath" of the .cf (TVP3dvnDataPath), only when no -datapath is given
//    (3DVN always gives one: saves/kirikiri/<name>/): the Windows macros mapped to Linux places
//      $(appdatapath), $(vistapath)   %APPDATA%      -> $KRKR_APPDATA, else $XDG_DATA_HOME
//      $(personalpath)                My Documents   -> $KRKR_PERSONAL, else $XDG_DATA_HOME
//      $(savedgamespath)              Saved Games    -> $KRKR_SAVEDGAMES, else $XDG_DATA_HOME
//      $(exepath), relative, none     the game folder ("savedata" when none, as on Windows)
//    ($XDG_DATA_HOME defaults to ~/.local/share.) A save folder inside a game folder that
//    cannot be written (a read-only mount) moves to $XDG_DATA_HOME/krkrsdl2/<game folder>/.

#include "tjsCommHead.h"
#include "DebugIntf.h"
#include "CharacterSet.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

std::string Lower(std::string s)
{
	for (char &c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
	return s;
}

bool IsDir(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }
bool IsFile(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode); }

std::string StripSlashes(std::string p)
{
	while (p.size() > 1 && p[p.size() - 1] == '/') p.erase(p.size() - 1);
	return p;
}

// the files of a folder, sorted
std::vector<std::string> List(const std::string &dir)
{
	std::vector<std::string> names;
	DIR *d = opendir(dir.c_str());
	if (!d) return names;
	while (struct dirent *e = readdir(d)) if (e->d_name[0] != '.') names.push_back(e->d_name);
	closedir(d);
	std::sort(names.begin(), names.end());
	return names;
}

// a name in the folder, case-insensitively ("" if none)
std::string Find(const std::string &dir, const char *name)
{
	for (const std::string &n : List(dir)) if (Lower(n) == name) return n;
	return std::string();
}

bool EndsWith(const std::string &s, const char *suffix)
{
	size_t n = strlen(suffix);
	return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

// the game's .exe files (not its uninstaller), lower-case sorted
std::vector<std::string> Exes(const std::string &dir)
{
	std::vector<std::string> exes;
	for (const std::string &n : List(dir))
	{
		std::string l = Lower(n);
		if (EndsWith(l, ".exe") && l.compare(0, 6, "uninst") != 0 && IsFile(dir + "/" + n)) exes.push_back(n);
	}
	return exes;
}

bool HasAppendedXp3(const std::string &path)
{
	// KiriKiri 2 finds an archive appended to its .exe by the XP3 header on a 16-byte boundary
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return false;
	static const unsigned char magic[11] = { 'X', 'P', '3', 0x0d, 0x0a, 0x20, 0x0a, 0x1a, 0x8b, 0x67, 0x01 };
	std::vector<unsigned char> buf(1 << 20);
	bool found = false;
	size_t got, base = 0;
	while (!found && (got = fread(buf.data(), 1, buf.size(), f)) > 0)
	{
		for (size_t i = 0; i + sizeof(magic) <= got; i += 16)
			if (!memcmp(&buf[i], magic, sizeof(magic)) && base + i > 0) { found = true; break; }
		base += got;
	}
	fclose(f);
	return found;
}

std::string Env(const char *name)
{
	const char *v = getenv(name);
	return v && *v ? std::string(v) : std::string();
}

std::string XdgDataHome()
{
	std::string x = Env("XDG_DATA_HOME");
	if (!x.empty() && x[0] == '/') return StripSlashes(x);
	std::string home = Env("HOME");
	return (home.empty() ? std::string("/tmp") : StripSlashes(home)) + "/.local/share";
}

void Replace(std::string &s, const std::string &from, const std::string &to)
{
	// case-insensitive, as Windows paths are
	std::string lower = Lower(s), lfrom = Lower(from);
	size_t at = 0;
	while ((at = lower.find(lfrom, at)) != std::string::npos)
	{
		s.replace(at, from.size(), to);
		lower.replace(at, from.size(), Lower(to));
		at += to.size();
	}
}

bool Writable(const std::string &dir)
{
	// the deepest existing folder of dir can be written to
	std::string p = StripSlashes(dir);
	while (!p.empty() && !IsDir(p))
	{
		size_t slash = p.find_last_of('/');
		if (slash == std::string::npos || slash == 0) return false;
		p = p.substr(0, slash);
	}
	return !p.empty() && access(p.c_str(), W_OK) == 0;
}

// mkdir -p, matching existing folders case-insensitively (the engine looks names up so), so the
// folder gets the game's spelling (AkabeiSoft2/G_Senjou_no_Maou) instead of the engine's lower
// case storage name; returns the path as it is on disk
std::string MakeFolders(const std::string &path)
{
	std::string done;
	size_t pos = 1;
	while (pos <= path.size())
	{
		size_t slash = path.find('/', pos);
		if (slash == std::string::npos) slash = path.size();
		std::string part = path.substr(pos, slash - pos);
		pos = slash + 1;
		if (part.empty()) continue;
		std::string parent = done.empty() ? std::string("/") : done;
		std::string found = IsDir(parent + (done.empty() ? "" : "/") + part) ? part : Find(parent, Lower(part).c_str());
		if (found.empty() || !IsDir(done + "/" + found))
		{
			found = part;
			if (mkdir((done + "/" + found).c_str(), 0755) != 0 && !IsDir(done + "/" + found)) return path;
		}
		done += "/" + found;
	}
	return done.empty() ? path : done;
}

} // namespace

// The game's folder: the folder given, or the folder of the file given ("" if none given)
std::string TVP3dvnGameDir(const std::string &arg)
{
	if (arg.empty()) return std::string();
	std::string a = StripSlashes(arg);
	if (IsDir(a)) return a;
	size_t slash = a.find_last_of('/');
	if (slash == std::string::npos) return ".";
	return slash ? a.substr(0, slash) : std::string("/");
}

// A game folder given on the command line: what to start (UTF-8, local path): "folder/",
// "folder/data.xp3>" or "folder/game.exe>"
std::string TVP3dvnProjectEntry(const std::string &folder)
{
	std::string dir = StripSlashes(folder);
	if (!Find(dir, "startup.tjs").empty()) return dir + "/";
	std::string xp3 = Find(dir, "data.xp3");
	if (!xp3.empty() && IsFile(dir + "/" + xp3)) return dir + "/" + xp3 + ">";
	std::string data = Find(dir, "data");
	if (!data.empty() && IsDir(dir + "/" + data) && !Find(dir + "/" + data, "startup.tjs").empty())
		return dir + "/" + data + "/";
	for (const std::string &exe : Exes(dir))
		if (HasAppendedXp3(dir + "/" + exe)) return dir + "/" + exe + ">";
	return dir + "/";
}

// The game's <exe>.cf as option lines ("name=value"; NULL if none)
std::vector<std::string> *TVP3dvnReadCf(const std::string &gamedir)
{
	if (gamedir.empty()) return NULL;
	std::string cf;
	for (const std::string &exe : Exes(gamedir))
	{
		std::string want = Lower(exe.substr(0, exe.size() - 4) + ".cf");
		std::string found = Find(gamedir, want.c_str());
		if (!found.empty()) { cf = gamedir + "/" + found; break; }
	}
	if (cf.empty())
	{
		// no .exe: the folder's only .cf
		std::vector<std::string> cfs;
		for (const std::string &n : List(gamedir)) if (EndsWith(Lower(n), ".cf")) cfs.push_back(n);
		if (cfs.size() == 1) cf = gamedir + "/" + cfs[0];
	}
	if (cf.empty()) return NULL;
	FILE *f = fopen(cf.c_str(), "rb");
	if (!f) return NULL;
	std::vector<std::string> *lines = new std::vector<std::string>();
	char buf[8192];
	while (fgets(buf, sizeof(buf), f))
	{
		std::string line = buf;
		while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
			line.erase(line.size() - 1);
		if (line.empty() || line[0] == ';' || line.find('=') == std::string::npos) continue;
		lines->push_back(line);
	}
	fclose(f);
	TVPAddImportantLog(ttstr(TJS_W("(3DVN) configuration file: ")) + ttstr(cf.c_str()) +
		TJS_W(" (") + ttstr((tjs_int)lines->size()) + TJS_W(" options)"));
	return lines;
}

// The save folder (with a trailing slash) for the datapath option as the game gives it
tjs_string TVP3dvnDataPath(const tjs_string &datapath16, const std::string &gamedir)
{
	std::string dp;
	TVPUtf16ToUtf8(dp, datapath16);
	std::string game = gamedir.empty() ? std::string(".") : gamedir;
	{
		char *real = realpath(game.c_str(), NULL);
		if (real) { game = real; free(real); }
	}
	if (dp.empty()) dp = "$(exepath)\\savedata";   // KiriKiri 2's default
	std::replace(dp.begin(), dp.end(), '\\', '/');
	std::string data = XdgDataHome();
	std::string appdata = Env("KRKR_APPDATA"), personal = Env("KRKR_PERSONAL"), saved = Env("KRKR_SAVEDGAMES");
	Replace(dp, "$(exepath)", game);
	Replace(dp, "$(appdatapath)", appdata.empty() ? data : StripSlashes(appdata));
	Replace(dp, "$(vistapath)", appdata.empty() ? data : StripSlashes(appdata));
	Replace(dp, "$(personalpath)", personal.empty() ? data : StripSlashes(personal));
	Replace(dp, "$(savedgamespath)", saved.empty() ? data : StripSlashes(saved));
	if (dp.size() >= 2 && dp[1] == ':') dp = dp.substr(2);   // a drive letter: from the root
	if (dp.empty() || dp[0] != '/') dp = game + "/" + dp;
	dp = StripSlashes(dp);

	// inside a game folder that cannot be written: the user's data folder instead
	std::string inside = game + "/";
	if ((dp == game || dp.compare(0, inside.size(), inside) == 0) && !Writable(dp))
	{
		std::string base = game.substr(game.find_last_of('/') + 1);
		if (base.empty()) base = "game";
		std::string rest = dp == game ? std::string() : dp.substr(inside.size() - 1);
		std::string moved = data + "/krkrsdl2/" + base + rest;
		TVPAddImportantLog(ttstr(TJS_W("(3DVN) the game folder cannot be written: saves in ")) + ttstr(moved.c_str()));
		dp = moved;
	}
	if (Writable(dp)) dp = MakeFolders(dp);
	dp += "/";
	tjs_string out;
	TVPUtf8ToUtf16(out, dp);
	return out;
}
