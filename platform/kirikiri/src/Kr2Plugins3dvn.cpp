// 3DVN: stand-ins for more Windows plugins of KiriKiri 2 games (first for Fate/hollow ataraxia
// and its English patch), called from TVP3dvnBuiltinPlugin (Builtin3dvn.cpp) with the plugin's
// lower-case file name. Written here from what the games' scripts call; none of the plugins' code.
//
//  native (C++):
//    fstat.dll      Storages.fstat / dirlist / isExistentDirectory / createDirectory /
//                   removeDirectory / deleteFile / moveFile / copyFile (local files)
//    scriptsEx.dll  Scripts.getObjectKeys / getObjectCount
//  script (TJS, below):
//    util.dll       TYPE-MOON's helpers: files and folders, date, clipboard (none), fonts
//    resize.dll     AreaAverageReducation (a smooth reduction)
//    filter.dll     Blur, Stretch, Noise, haze (rows waved); Lens / Smudge / Vortex /
//                   Contrast do nothing yet
//    slideopen.dll  a slide-open wipe (from the middle; the original's shapes are not known)
//    drawer.dll     drawLine / drawAALine / drawAATriangle (flow chart)
//    dirlist.dll    getDirList
//    wallpaper.dll, firespark.dll: nothing (desktop wallpaper; a spark particle effect)
//    kri18n.dll     gettext-style translations (__, _x, _n, loadMoFile) read from the .po
//                   next to the .mo
//    addFont.dll    System.addFont
//    kratrac9.dll   ATRAC9 voices (.at9): Atrac9Dec3dvn.cpp (LibAtrac9)
//    kropus.dll     Ogg Opus voices (.opus): Kirikiri Z's own decoder (always registered)
//    wumsadp.dll, wutcwf.dll (MS-ADPCM / TCWF sound): not needed (the game's sounds are PCM);
//    win32dialog.dll, menu.dll, imagesaver.dll, KAGParser.dll (built in already): nothing

#include "tjsCommHead.h"
#include "tjsNative.h"
#include "tjsArray.h"
#include "tjsDictionary.h"
#include "StorageIntf.h"
#include "DebugIntf.h"
#include "ScriptMgnIntf.h"
#include "CharacterSet.h"
#include "MsgIntf.h"
#include <string>
#include <set>
#include <vector>
#include <cstdio>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>

bool TVP3dvnBuiltinEffects(const std::string &key);   // Effects3dvn.cpp

namespace {

bool LocalPath(const ttstr &storage, std::string &out)
{
	ttstr name = TVPNormalizeStorageName(storage);
	try { TVPGetLocalName(name); } catch (...) { return false; }
	if (name.IsEmpty()) return false;
	if (!TVPUtf16ToUtf8(out, name.AsStdString())) return false;
	while (out.size() > 1 && out[out.size() - 1] == '/') out.erase(out.size() - 1);
	return true;
}

void SetMember(iTJSDispatch2 *obj, const tjs_char *name, const tTJSVariant &v)
{
	tTJSVariant val = v;
	obj->PropSet(TJS_MEMBERENSURE, name, NULL, &val, obj);
}

void ArrayAdd(iTJSDispatch2 *array, const tTJSVariant &v)
{
	tTJSVariant val = v;
	tTJSVariant *args[] = { &val };
	array->FuncCall(0, TJS_W("add"), NULL, NULL, 1, args, array);
}

enum Kind { kFstat, kDirlist, kIsDir, kMkdir, kRmdir, kDelete, kMove, kCopy, kObjectKeys, kObjectCount };

class Function : public tTJSNativeFunction
{
	Kind K;
public:
	Function(Kind k) : K(k) {}
protected:
	tjs_error Process(tTJSVariant *result, tjs_int numparams, tTJSVariant **param, iTJSDispatch2 *objthis)
	{
		if (K == kObjectKeys || K == kObjectCount)
		{
			if (numparams < 1 || param[0]->Type() != tvtObject) return TJS_E_BADPARAMCOUNT;
			iTJSDispatch2 *obj = param[0]->AsObjectNoAddRef();
			iTJSDispatch2 *keys = TJSCreateArrayObject();
			struct Lister : public tTJSDispatch
			{
				iTJSDispatch2 *Keys;
				tjs_int Count = 0;
				tjs_error TJS_INTF_METHOD FuncCall(tjs_uint32, const tjs_char *, tjs_uint32 *, tTJSVariant *result,
					tjs_int numparams, tTJSVariant **param, iTJSDispatch2 *)
				{
					if (numparams > 1 && !((tjs_int)*param[1] & TJS_HIDDENMEMBER)) { ArrayAdd(Keys, *param[0]); Count++; }
					if (result) *result = (tjs_int)1;
					return TJS_S_OK;
				}
			};
			Lister *lister = new Lister();
			lister->Keys = keys;
			tTJSVariantClosure closure(lister, NULL);
			obj->EnumMembers(TJS_IGNOREPROP, &closure, obj);
			tjs_int count = lister->Count;
			lister->Release();
			if (result)
			{
				if (K == kObjectKeys) *result = tTJSVariant(keys, keys);
				else *result = count;
			}
			keys->Release();
			return TJS_S_OK;
		}
		if (numparams < 1) return TJS_E_BADPARAMCOUNT;
		std::string path;
		bool local = LocalPath(*param[0], path);
		struct stat st;
		switch (K)
		{
		case kFstat:
		{
			if (!local || stat(path.c_str(), &st) != 0)
			{
				// an archive member: its size only
				ttstr name = *param[0];
				if (!TVPIsExistentStorage(name)) TVPThrowExceptionMessage(TJS_W("file not found: %1"), name);
				tTJSBinaryStream *s = TVPCreateStream(TVPGetPlacedPath(name), TJS_BS_READ);
				tjs_int64 size = (tjs_int64)s->GetSize();
				delete s;
				iTJSDispatch2 *d = TJSCreateDictionaryObject();
				SetMember(d, TJS_W("size"), size);
				if (result) *result = tTJSVariant(d, d);
				d->Release();
				return TJS_S_OK;
			}
			iTJSDispatch2 *d = TJSCreateDictionaryObject();
			SetMember(d, TJS_W("size"), (tjs_int64)st.st_size);
			SetMember(d, TJS_W("isFile"), (tjs_int)S_ISREG(st.st_mode));
			SetMember(d, TJS_W("isDirectory"), (tjs_int)S_ISDIR(st.st_mode));
			SetMember(d, TJS_W("mtime"), (tjs_int64)st.st_mtime * 1000);
			SetMember(d, TJS_W("atime"), (tjs_int64)st.st_atime * 1000);
			SetMember(d, TJS_W("ctime"), (tjs_int64)st.st_ctime * 1000);
			if (result) *result = tTJSVariant(d, d);
			d->Release();
			return TJS_S_OK;
		}
		case kDirlist:
		{
			// names in the folder, folders with a "/" after them (as fstat.dll / dirlist.dll)
			DIR *dir = local ? opendir(path.c_str()) : NULL;
			if (!dir) TVPThrowExceptionMessage(TJS_W("Directory not found: %1"), ttstr(*param[0]));
			iTJSDispatch2 *array = TJSCreateArrayObject();
			std::set<std::string> names;
			while (struct dirent *e = readdir(dir))
			{
				std::string n = e->d_name;
				if (n == "." || n == "..") continue;
				struct stat est;
				if (stat((path + "/" + n).c_str(), &est) == 0 && S_ISDIR(est.st_mode)) n += "/";
				names.insert(n);
			}
			closedir(dir);
			for (const std::string &n : names)
			{
				tjs_string w;
				TVPUtf8ToUtf16(w, n);
				ArrayAdd(array, ttstr(w.c_str()));
			}
			if (result) *result = tTJSVariant(array, array);
			array->Release();
			return TJS_S_OK;
		}
		case kIsDir:
			if (result) *result = (tjs_int)(local && stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode));
			return TJS_S_OK;
		case kMkdir:
		{
			bool ok = local && (mkdir(path.c_str(), 0777) == 0 || (stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)));
			if (result) *result = (tjs_int)ok;
			return TJS_S_OK;
		}
		case kRmdir:
			if (result) *result = (tjs_int)(local && rmdir(path.c_str()) == 0);
			return TJS_S_OK;
		case kDelete:
			if (result) *result = (tjs_int)(local && unlink(path.c_str()) == 0);
			return TJS_S_OK;
		case kMove:
		case kCopy:
		{
			if (numparams < 2) return TJS_E_BADPARAMCOUNT;
			std::string to;
			bool ok = local && LocalPath(*param[1], to);
			if (ok && K == kMove) ok = rename(path.c_str(), to.c_str()) == 0;
			else if (ok)
			{
				bool fail_if_exists = numparams > 2 && param[2]->Type() != tvtVoid && (tjs_int)*param[2];
				if (fail_if_exists && stat(to.c_str(), &st) == 0) ok = false;
				FILE *in = ok ? fopen(path.c_str(), "rb") : NULL;
				FILE *out = in ? fopen(to.c_str(), "wb") : NULL;
				ok = in && out;
				char buf[65536];
				size_t n;
				while (ok && (n = fread(buf, 1, sizeof(buf), in)) > 0) ok = fwrite(buf, 1, n, out) == n;
				if (in) fclose(in);
				if (out && fclose(out) != 0) ok = false;
			}
			if (result) *result = (tjs_int)ok;
			return TJS_S_OK;
		}
		default:
			return TJS_S_OK;
		}
	}
};

void AddFunctions(const tjs_char *classname, const std::vector<std::pair<const tjs_char *, Kind> > &list)
{
	iTJSDispatch2 *global = TVPGetScriptDispatch();
	if (!global) return;
	tTJSVariant cls;
	if (TJS_SUCCEEDED(global->PropGet(0, classname, NULL, &cls, global)) && cls.Type() == tvtObject)
	{
		iTJSDispatch2 *obj = cls.AsObjectNoAddRef();
		for (auto &f : list)
		{
			tTJSVariant have;
			if (TJS_SUCCEEDED(obj->PropGet(0, f.first, NULL, &have, obj)) && have.Type() != tvtVoid) continue;
			iTJSDispatch2 *func = new Function(f.second);
			tTJSVariant v(func, NULL);
			func->Release();
			obj->PropSet(TJS_MEMBERENSURE, f.first, NULL, &v, obj);
		}
	}
	global->Release();
}

const char UtilScript[] = R"TJS(
// util.dll (TYPE-MOON): files and folders, date and time, window state, clipboard, fonts
// The save-folder question of a first start: the engine's data folder (-datapath)
function SelectDirectory(title, initdir) { return System.dataPath; }
function CalcPCID() { return "3dvn"; }
function IsActiveWindow(win) { return true; }
function IsWindowShow(win) { return true; }
function ShowWindow(win, show) {}
function ExistDirectory(dir) { return Storages.isExistentDirectory(dir.length && dir[dir.length - 1] == "/" ? dir : dir + "/"); }
function CreateDirectory(dir) { return Storages.createDirectory(dir); }
function RemoveDirectory(dir) { return Storages.removeDirectory(dir); }
function DeleteFile(file) { return Storages.deleteFile(file); }
function MoveFile(from, to) { return Storages.moveFile(from, to); }
function CopyFile(from, to, failIfExists) { return Storages.copyFile(from, to, failIfExists); }
function GetFileSize(file) { if(!Storages.isExistentStorage(file)) return -1; return Storages.fstat(file).size; }
function GetFileTime(file) { try { return Storages.fstat(file).mtime; } catch(e) { return 0; } }
function GetDatetime()
{
	var d = new Date();
	return %[ year:d.getYear(), mon:d.getMonth() + 1, day:d.getDate(), wday:d.getDay(),
		hour:d.getHours(), minute:d.getMinutes(), second:d.getSeconds() ];
}
function SetClipboardText(text) {}
function GetClipboardText() { return ""; }
function GetClipboardTextWithoutControlChar() { return ""; }
function enabledIME() {}
var showFixedPitchOnlyInFontSelector = false;
function enumFont(win, fonts)
{
	var list = [];
	try { list = win.primaryLayer.font.getList(0); } catch(e) {}
	if(fonts !== void) fonts.assign(list);
	return list;
}
)TJS";

const char ResizeScript[] = R"TJS(
// resize.dll: reduce src into dst (the original averages areas; smooth stretching here)
function AreaAverageReducation(src, dst)
{
	dst.operateStretch(0, 0, dst.imageWidth, dst.imageHeight, src, 0, 0, src.imageWidth, src.imageHeight,
		omOpaque, 255, stFastLinear);
}
)TJS";

const char FilterScript[] = R"TJS(
// filter.dll (TYPE-MOON's effects)
function Blur(elm)
{
	var l = elm.layer, n = elm.level !== void ? +elm.level : (elm.power !== void ? +elm.power : 1);
	if(l !== void && n > 0) l.doBoxBlur(n, n);
}
function Stretch(p)
{
	var s = p.src, d = p.dest;
	d.operateStretch(+p.dleft, +p.dtop, +p.dwidth, +p.dheight, s,
		p.sleft !== void ? +p.sleft : 0, p.stop !== void ? +p.stop : 0,
		p.swidth !== void ? +p.swidth : s.imageWidth, p.sheight !== void ? +p.sheight : s.imageHeight,
		omAlpha, p.opacity !== void ? +p.opacity : 255, stFastLinear);
}
function Noise(p)
{
	var l = p.layer;
	if(l === void) return;
	if(l.imageWidth != l.width || l.imageHeight != l.height) l.setImageSize(l.width, l.height);
	if(typeof l.generateWhiteNoise != "undefined") l.generateWhiteNoise();
}
function Contrast(p) {}
function Smudge(p) {}
function Vortex(p) {}
function InitLens(p) {}
function Lens(p) {}
function ReleaseLens(p) {}
// heat haze: each row of src shifted sideways by the waves (cos(a * theta + b) * c, theta from
// the row and the time), the strength scaled by per
var tvp3dvnHaze;
function initHaze(obj) { tvp3dvnHaze = obj; }
function doHaze(p)
{
	var h = tvp3dvnHaze, src = p.src, dest = p.dest;
	if(h === void || src === void || dest === void) return;
	var w = dest.imageWidth, ht = dest.imageHeight, per = p.per !== void ? +p.per : 1;
	dest.fillRect(0, 0, w, ht, p.bgcolor !== void ? +p.bgcolor : 0xff000000);
	var waves = h.waves, t = +p.tick * h.speed, k = h.cycle * Math.PI * 2 / 4096;
	for(var y = 0; y < ht; y += 2)
	{
		var theta = y * k + t, dx = 0;
		for(var i = 0; i < waves.count; i++) dx += Math.cos(waves[i][0] * theta + waves[i][1]) * waves[i][2];
		dest.copyRect(int(dx * per), y, src, 0, y, src.imageWidth, 2);
	}
}
function endHaze() { tvp3dvnHaze = void; }
)TJS";

const char SlideOpenScript[] = R"TJS(
// slideopen.dll: src revealed over dest from the middle outwards (closing: the reverse)
var tvp3dvnSlide;
function initSlideOpen(obj)
{
	tvp3dvnSlide = obj;
	var d = obj.dest;
	obj.tvp3dvnBase = new global.Layer(d.window, d);
	obj.tvp3dvnBase.setImageSize(d.imageWidth, d.imageHeight);
	obj.tvp3dvnBase.copyRect(0, 0, d, 0, 0, d.imageWidth, d.imageHeight);
}
function drawSlideOpen(per)
{
	var o = tvp3dvnSlide;
	if(o === void) return;
	var d = o.dest, s = o.src, w = d.imageWidth, h = d.imageHeight;
	if(!o.open) per = 1 - per;
	d.copyRect(0, 0, o.tvp3dvnBase, 0, 0, w, h);
	var half = int(w * per / 2);
	if(half > 0) d.copyRect(w \ 2 - half, 0, s, w \ 2 - half, 0, half * 2, h);
}
function finishSlideOpen()
{
	if(tvp3dvnSlide !== void && tvp3dvnSlide.tvp3dvnBase !== void)
	{
		invalidate tvp3dvnSlide.tvp3dvnBase;
		tvp3dvnSlide.tvp3dvnBase = void;
	}
	tvp3dvnSlide = void;
}
)TJS";

const char DrawerScript[] = R"TJS(
// drawer.dll: lines and triangles on a layer (flow chart)
function drawLine(lay, x1, y1, x2, y2, color)
{
	x1 = int x1; y1 = int y1; x2 = int x2; y2 = int y2;
	if(color < 0x1000000) color |= 0xff000000;
	var dx = Math.abs(x2 - x1), dy = Math.abs(y2 - y1);
	var steps = dx > dy ? dx : dy;
	if(steps == 0) { lay.fillRect(x1, y1, 1, 1, color); return; }
	if(x1 == x2 || y1 == y2)
	{
		lay.fillRect(x1 < x2 ? x1 : x2, y1 < y2 ? y1 : y2, dx + 1, dy + 1, color);
		return;
	}
	for(var i = 0; i <= steps; i++)
		lay.fillRect(int(x1 + (x2 - x1) * i / steps + 0.5), int(y1 + (y2 - y1) * i / steps + 0.5), 1, 1, color);
}
function drawAALine(lay, x1, y1, x2, y2, color) { drawLine(lay, x1, y1, x2, y2, color); }
function drawAATriangle(lay, x1, y1, x2, y2, x3, y3, color)
{
	if(lay === void || x3 === void) return;
	if(color < 0x1000000) color |= 0xff000000;
	var minY = int Math.min(y1, y2, y3), maxY = int Math.max(y1, y2, y3);
	var pts = [[x1, y1], [x2, y2], [x3, y3]];
	for(var y = minY; y <= maxY; y++)
	{
		var xs = [];
		for(var i = 0; i < 3; i++)
		{
			var a = pts[i], b = pts[(i + 1) % 3];
			if((a[1] <= y && b[1] > y) || (b[1] <= y && a[1] > y))
				xs.add(a[0] + (y - a[1]) * (b[0] - a[0]) / (b[1] - a[1]));
		}
		if(xs.count >= 2)
		{
			var l = int Math.min(xs[0], xs[1]), r = int Math.max(xs[0], xs[1]);
			lay.fillRect(l, y, r - l + 1, 1, color);
		}
	}
}
)TJS";

const char DirlistScript[] = R"TJS(
// dirlist.dll
function getDirList(dir) { return Storages.dirlist(dir); }
)TJS";

const char WallpaperScript[] = R"TJS(
// wallpaper.dll: the desktop wallpaper (not changed here)
function setwallpaper(elm) { return false; }
function getwallpaper() { return ""; }
)TJS";

const char FireSparkScript[] = R"TJS(
// firespark.dll: a spark particle effect (not drawn yet)
function initFireSpark(layer, param) {}
function drawFireSpark(param) {}
function changeFireSpark(param) {}
function finishFireSpark() {}
)TJS";

const char I18nScript[] = R"TJS(
// kri18n.dll: gettext-style translations. A .mo's texts are read from the .po beside it.
var tvp3dvnI18n = %[];
function _x(text, context = "", domain = "default")
{
	var d = tvp3dvnI18n[domain];
	if(d === void) return text;
	var r = d[context + "\x04" + text];
	return (r === void || r == "") ? text : r;
}
function __(text, domain = "default") { return _x(text, "", domain); }
function _n(single, plural, n, domain = "default") { return __(n == 1 ? single : plural, domain); }
function removeAllMO() { (Dictionary.clear incontextof tvp3dvnI18n)(); }
function tvp3dvnPoString(line)
{
	var a = line.indexOf('"'), b = line.length - 1;
	while(b > a && line[b] != '"') b--;
	if(a < 0 || b <= a) return "";
	var s = line.substr(a + 1, b - a - 1), out = "";
	for(var i = 0; i < s.length; i++)
	{
		var c = s[i];
		if(c == "\\" && i + 1 < s.length)
		{
			c = s[++i];
			if(c == "n") c = "\n"; else if(c == "t") c = "\t"; else if(c == "r") c = "\r";
		}
		out += c;
	}
	return out;
}
function loadMoFile(mo, domain = "default")
{
	var po = Storages.chopStorageExt(mo) + ".po";
	if(!Storages.isExistentStorage(po)) return false;
	var lines = [].load(po), dict = %[], ctx = "", id = void, str = void, cur = void;
	var flush = function(dict, ctx, id, str) { if(id !== void && str !== void && id != "") dict[ctx + "\x04" + id] = str; };
	for(var i = 0; i <= lines.count; i++)
	{
		var l = i < lines.count ? lines[i] : "";
		if(l.length && l[0] == '"') { var t = tvp3dvnPoString(l); if(cur == "ctx") ctx += t; else if(cur == "id") id += t; else if(cur == "str") str += t; continue; }
		if(l.substr(0, 7) == "msgctxt") { flush(dict, ctx, id, str); ctx = tvp3dvnPoString(l); id = void; str = void; cur = "ctx"; }
		else if(l.substr(0, 12) == "msgid_plural") { cur = "plural"; }
		else if(l.substr(0, 5) == "msgid") { if(cur == "str") { flush(dict, ctx, id, str); ctx = ""; str = void; } id = tvp3dvnPoString(l); cur = "id"; }
		else if(l.substr(0, 6) == "msgstr") { if(str === void) { str = tvp3dvnPoString(l); cur = "str"; } else cur = "skip"; }
		else if(l == "" || l[0] == "#") { if(cur == "str" || cur == "skip") { flush(dict, ctx, id, str); ctx = ""; id = void; str = void; } cur = void; }
	}
	tvp3dvnI18n[domain] = dict;
	return true;
}
)TJS";

const char AddFontScript[] = R"TJS(
// addFont.dll
if(typeof System.addFont == "undefined") System.addFont = function(file, priv) { try { return Font.addFont(file); } catch(e) { return void; } };
)TJS";

std::set<std::string> Done;

void RunOnce(const std::string &key, const char *script)
{
	if (Done.count(key)) return;
	Done.insert(key);
	TVPExecuteScript(ttstr(script), ttstr((key + " (3DVN)").c_str()), 0);
}

} // namespace

// Storages / Scripts members of fstat.dll and scriptsEx.dll: there from the start (the
// script stand-ins use them too)
void TVP3dvnRegisterFileFunctions()
{
	AddFunctions(TJS_W("Storages"), {
		{ TJS_W("fstat"), kFstat }, { TJS_W("dirlist"), kDirlist }, { TJS_W("isExistentDirectory"), kIsDir },
		{ TJS_W("createDirectory"), kMkdir }, { TJS_W("removeDirectory"), kRmdir }, { TJS_W("deleteFile"), kDelete },
		{ TJS_W("moveFile"), kMove }, { TJS_W("copyFile"), kCopy } });
	AddFunctions(TJS_W("Scripts"), { { TJS_W("getObjectKeys"), kObjectKeys }, { TJS_W("getObjectCount"), kObjectCount } });
}

void TVP3dvnRegisterAtrac9();   // Atrac9Dec3dvn.cpp

bool TVP3dvnBuiltinKr2Plugins(const std::string &key)
{
	struct Entry { const char *name; const char *script; const tjs_char *what; };
	static const Entry list[] = {
		{ "util.dll", UtilScript, TJS_W("files, date, window helpers (built in)") },
		{ "resize.dll", ResizeScript, TJS_W("image reduction (built in)") },
		{ "filter.dll", FilterScript, TJS_W("blur, stretch, noise, haze (built in; lens, smudge, vortex, contrast: nothing yet)") },
		{ "slideopen.dll", SlideOpenScript, TJS_W("slide-open wipe (built in, approximate)") },
		{ "drawer.dll", DrawerScript, TJS_W("lines and triangles (built in)") },
		{ "dirlist.dll", DirlistScript, TJS_W("folder listing (built in)") },
		{ "wallpaper.dll", WallpaperScript, TJS_W("desktop wallpaper: stand-in") },
		{ "firespark.dll", FireSparkScript, TJS_W("spark particles: stand-in (not drawn)") },
		{ "kri18n.dll", I18nScript, TJS_W("translations (.po) (built in)") },
		{ "addfont.dll", AddFontScript, TJS_W("System.addFont (built in)") },
		{ "fstat.dll", NULL, TJS_W("Storages file functions (built in)") },
		{ "scriptsex.dll", NULL, TJS_W("Scripts.getObjectKeys / getObjectCount (built in)") },
		{ "wumsadp.dll", NULL, TJS_W("MS-ADPCM sound: stand-in (not needed: PCM sounds)") },
		{ "wutcwf.dll", NULL, TJS_W("TCWF sound: stand-in (not needed: PCM sounds)") },
		{ "kropus.dll", NULL, TJS_W("Ogg Opus sound (.opus): Kirikiri Z's built-in decoder (opusfile)") },
		{ "kratrac9.dll", NULL, TJS_W("ATRAC9 sound (.at9): built in (LibAtrac9)") },
		{ "libatrac9.dll", NULL, TJS_W("ATRAC9 sound (.at9): built in (LibAtrac9)") },
		{ "win32dialog.dll", NULL, TJS_W("Windows dialogs: stand-in") },
		{ "menu.dll", NULL, TJS_W("menu bar: stand-in (MenuItem from the prelude)") },
		{ "imagesaver.dll", NULL, TJS_W("image saving: stand-in") },
		{ "kagparser.dll", NULL, TJS_W("built in (libkagparser)") },
		{ "microcount.dll", NULL, TJS_W("stand-in") },
	};
	for (const Entry &e : list)
	{
		if (key != e.name) continue;
		if (key == "filter.dll") TVP3dvnBuiltinEffects("layereximage.dll");   // generateWhiteNoise for Noise
		if (key == "fstat.dll" || key == "scriptsex.dll") TVP3dvnRegisterFileFunctions();
		if (key == "kratrac9.dll" || key == "libatrac9.dll") TVP3dvnRegisterAtrac9();   // Atrac9Dec3dvn.cpp
		if (e.script) RunOnce(key, e.script);
		if (!Done.count(key + "/log"))
		{
			Done.insert(key + "/log");
			TVPAddLog(ttstr(TJS_W("(3DVN) ")) + ttstr(e.name) + TJS_W(": ") + e.what);
		}
		return true;
	}
	return false;
}
