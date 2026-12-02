// 3DVN additions to Kirikiri SDL2: built-in stand-ins for the Windows plugins that
// KiriKiri 2 games link (Plugins.link("wuvorbis.dll") and so on), so commercial games such as
// G-Senjou no Maou start without their DLLs.
//
//   wuvorbis.dll      Ogg Vorbis music and voices: a wave decoder built on stb_vorbis
//   windowEx.dll, layeredwindow.dll, MenuFocus.dll, fftgraph.dll, kagexopt.dll
//                     Windows window handling: nothing to do here
//   extrans.dll, layerExImage.dll
//                     transitions and image effects, built in (Effects3dvn.cpp)
//   krmovie.dll       movies: Movie3dvn.cpp
//   util.dll, filter.dll, fstat.dll, kri18n.dll and more (Fate/hollow ataraxia and its English
//                     patch): Kr2Plugins3dvn.cpp
//
// A plugin a game links that is neither built in nor present is logged and skipped instead
// of stopping the game (TVP3dvnPluginMissing).

#include "tjsCommHead.h"
#include "WaveIntf.h"
#include "StorageIntf.h"
#include "DebugIntf.h"
#include "ScriptMgnIntf.h"
#include "SysInitIntf.h"
#include <string>
#include <vector>
#include <algorithm>

#define STB_VORBIS_NO_STDIO
#include "stb_vorbis.h"

//---------------------------------------------------------------------------
// Ogg Vorbis decoder (wuvorbis.dll)
//---------------------------------------------------------------------------
class tTVPWD_3dvnVorbis : public tTVPWaveDecoder
{
	std::vector<unsigned char> Data;
	stb_vorbis *Vorbis;
	tTVPWaveFormat Format;

public:
	tTVPWD_3dvnVorbis(std::vector<unsigned char> &data, stb_vorbis *vorbis)
		: Vorbis(vorbis)
	{
		Data.swap(data);
		stb_vorbis_info info = stb_vorbis_get_info(Vorbis);
		Format.SamplesPerSec = info.sample_rate;
		Format.Channels = info.channels;
		Format.BitsPerSample = 16;
		Format.BytesPerSample = 2;
		Format.TotalSamples = stb_vorbis_stream_length_in_samples(Vorbis);
		Format.TotalTime = info.sample_rate ? Format.TotalSamples * 1000 / info.sample_rate : 0;
		Format.SpeakerConfig = 0;
		Format.IsFloat = false;
		Format.Seekable = true;
	}
	~tTVPWD_3dvnVorbis() { stb_vorbis_close(Vorbis); }
	void GetFormat(tTVPWaveFormat &format) { format = Format; }
	bool Render(void *buf, tjs_uint bufsamplelen, tjs_uint &rendered)
	{
		tjs_uint done = 0;
		short *out = (short *)buf;
		while (done < bufsamplelen)
		{
			int got = stb_vorbis_get_samples_short_interleaved(Vorbis, Format.Channels,
				out + done * Format.Channels, (int)((bufsamplelen - done) * Format.Channels));
			if (got <= 0) break;
			done += (tjs_uint)got;
		}
		rendered = done;
		return done == bufsamplelen;
	}
	bool SetPosition(tjs_uint64 samplepos)
	{
		if (Format.TotalSamples && samplepos >= Format.TotalSamples) return false;
		return stb_vorbis_seek(Vorbis, (unsigned int)samplepos) != 0;
	}
};

class tTVPWDC_3dvnVorbis : public tTVPWaveDecoderCreator
{
public:
	tTVPWaveDecoder *Create(const ttstr &storagename, const ttstr &extension)
	{
		if (extension.AsLowerCase() != TJS_W(".ogg")) return NULL;
		tTJSBinaryStream *stream = TVPCreateStream(storagename);
		if (!stream) return NULL;
		std::vector<unsigned char> data;
		try
		{
			tjs_uint64 size = stream->GetSize();
			if (size < 64 || size > 0x40000000) { delete stream; return NULL; }
			data.resize((size_t)size);
			stream->ReadBuffer(&data[0], (tjs_uint)size);
		}
		catch (...)
		{
			delete stream;
			return NULL;
		}
		delete stream;
		// only Vorbis: Ogg Opus stays with Kirikiri Z's own decoder
		if (memcmp(&data[0], "OggS", 4) != 0 || memcmp(&data[29], "vorbis", 6) != 0) return NULL;
		int error = 0;
		stb_vorbis *vorbis = stb_vorbis_open_memory(&data[0], (int)data.size(), &error, NULL);
		if (!vorbis) return NULL;
		return new tTVPWD_3dvnVorbis(data, vorbis);
	}
};

static tTVPWDC_3dvnVorbis TVP3dvnVorbisCreator;
static bool TVP3dvnVorbisRegistered = false;

//---------------------------------------------------------------------------
// plugin stand-ins
//---------------------------------------------------------------------------
static std::string TVP3dvnPluginKey(const ttstr &name)
{
	std::string s = name.AsLowerCase().AsNarrowStdString();
	size_t slash = s.find_last_of("/\\>");
	if (slash != std::string::npos) s = s.substr(slash + 1);
	return s;
}

bool TVP3dvnBuiltinEffects(const std::string &key);   // Effects3dvn.cpp

bool TVP3dvnBuiltinKr2Plugins(const std::string &key);   // Kr2Plugins3dvn.cpp
static std::vector<std::string> TVP3dvnHandledPlugins;   // linked here: Plugins.unlink takes them too

static bool TVP3dvnBuiltinPluginKey(const std::string &key, const ttstr &name);

// Returns true when the plugin is handled here (built in, or a stand-in).
bool TVP3dvnBuiltinPlugin(const ttstr &name)
{
	std::string key = TVP3dvnPluginKey(name);
	if (!TVP3dvnBuiltinPluginKey(key, name)) return false;
	if (std::find(TVP3dvnHandledPlugins.begin(), TVP3dvnHandledPlugins.end(), key) == TVP3dvnHandledPlugins.end())
		TVP3dvnHandledPlugins.push_back(key);
	return true;
}

// Plugins.unlink of a plugin handled here (or skipped as missing): nothing to unload
bool TVP3dvnBuiltinPluginUnload(const ttstr &name)
{
	std::string key = TVP3dvnPluginKey(name);
	return std::find(TVP3dvnHandledPlugins.begin(), TVP3dvnHandledPlugins.end(), key) != TVP3dvnHandledPlugins.end();
}

static bool TVP3dvnBuiltinPluginKey(const std::string &key, const ttstr &name)
{
	if (key == "wuvorbis.dll")
	{
		if (!TVP3dvnVorbisRegistered)
		{
			TVPRegisterWaveDecoderCreator(&TVP3dvnVorbisCreator);
			TVP3dvnVorbisRegistered = true;
		}
		TVPAddLog(TJS_W("(3DVN) wuvorbis.dll: built-in Ogg Vorbis decoder"));
		return true;
	}
	if (TVP3dvnBuiltinEffects(key)) return true;   // extrans.dll, layerExImage.dll: Effects3dvn.cpp
	if (TVP3dvnBuiltinKr2Plugins(key)) return true;   // util.dll, filter.dll, fstat.dll ...: Kr2Plugins3dvn.cpp
	static const char *const standins[] = {
		"windowex.dll", "layeredwindow.dll", "menufocus.dll", "fftgraph.dll", "kagexopt.dll",
		"krmovie.dll", "sys.tpm",
	};
	for (const char *s : standins)
	{
		if (key == s)
		{
			TVPAddLog(ttstr(TJS_W("(3DVN) ")) + name + TJS_W(": stand-in (not needed or not yet built in)"));
			return true;
		}
	}
	return false;
}

// A plugin that is neither built in nor in the game's files: log it and go on.
bool TVP3dvnPluginMissing(const ttstr &name)
{
	if (TVPIsExistentStorage(name)) return false;
	std::string key = TVP3dvnPluginKey(name);
	if (std::find(TVP3dvnHandledPlugins.begin(), TVP3dvnHandledPlugins.end(), key) == TVP3dvnHandledPlugins.end())
		TVP3dvnHandledPlugins.push_back(key);
	TVPAddLog(ttstr(TJS_W("(3DVN) plugin not available, skipped: ")) + name);
	return true;
}

//---------------------------------------------------------------------------
// TJS compatibility prelude: run before the game's startup.tjs. Classes and members that
// KiriKiri 2 on Windows has and Kirikiri SDL2 does not, as harmless stand-ins.
//---------------------------------------------------------------------------
static const char TVP3dvnPrelude[] =
	"// the Windows menu bar: built and kept, never shown (Kirikiri SDL2 has none)\n"
	"class MenuItem\n"
	"{\n"
	"	var caption = '', enabled = true, visible = true, group = 0;\n"
	"	var radio = false, shortcut = '', children = [], parent, owner, tvp3dvnChecked = false;\n"
	"	// a radio item checked: the others of its group (same parent) unchecked, as on Windows\n"
	"	property checked {\n"
	"		getter() { return tvp3dvnChecked; }\n"
	"		setter(v) {\n"
	"			tvp3dvnChecked = !!v;\n"
	"			if(!v || !radio || group == 0 || parent === void) return;\n"
	"			var c = parent.children;\n"
	"			for(var i = 0; i < c.count; i++) if(c[i] !== this && c[i].radio && c[i].group == group) c[i].tvp3dvnChecked = false;\n"
	"		}\n"
	"	}\n"
	"	function MenuItem(owner, caption) { this.owner = owner; this.caption = caption === void ? '' : caption; }\n"
	"	function finalize() {}\n"
	"	function add(item) { children.add(item); item.parent = this; }\n"
	"	function insert(item, index) { children.insert(index, item); item.parent = this; }\n"
	"	function remove(item) { children.remove(item); }\n"
	"	function popup(flags, x, y) {}\n"
	"	function onClick() {}\n"
	"	property count { getter() { return children.count; } }\n"
	"	property index { getter() { return parent === void ? -1 : parent.children.find(this); } }\n"
	"	property root { getter() { var p = this; while(p.parent !== void) p = p.parent; return p; } }\n"
	"}\n"
	"// KAGParser: built into KiriKiri 2, a plugin library in Kirikiri Z; KAG games need it\n"
	"if(typeof global.KAGParser == 'undefined')\n"
	"{\n"
	"	var kag = System.getArgument('-3dvn-plugindir');\n"
	"	kag = (kag === void ? System.exePath : kag) + 'libkagparser.so';\n"
	"	if(Storages.isExistentStorage(kag)) Plugins.link(kag);\n"
	"}\n"
	"// a real font for the default face (SDL builds list no system fonts): font.ttf next to\n"
	"// the engine; games' own pre-rendered fonts (.tft) map onto it\n"
	"{\n"
	"	var ttf = System.getArgument('-3dvn-fontfile');\n"
	"	if(ttf === void) ttf = System.exePath + 'font.ttf';\n"
	"	if(Storages.isExistentStorage(ttf))\n"
	"	{\n"
	"		var faces = Font.addFont(ttf);\n"
	"		if(faces !== void && faces.count > 0) System.setArgument('-deffont', faces[0]);\n"
	"	}\n"
	"}\n"
	"// a Japanese font (font-ja.otf next to the engine, or -fontfileja=FILE): drawn where a game\n"
	"// names a Japanese face it does not have (MS Gothic): see patches/krkrz-fontja.patch\n"
	"{\n"
	"	var ja = System.getArgument('-3dvn-fontfileja');\n"
	"	if(ja !== void && Storages.isExistentStorage(ja)) try\n"
	"	{\n"
	"		var faces = Font.addFont(ja);\n"
	"		if(faces !== void && faces.count > 0) System.setArgument('-3dvn-deffontja', faces[0]);\n"
	"	}\n"
	"	catch(e) { Debug.message('(3DVN) Japanese font ' + ja + ': ' + e.message); }\n"
	"}\n"
	"// every window's menu bar (window.menu): one shared root that is never shown\n"
	"if(typeof Window.menu == 'undefined') Window.menu = new MenuItem(void, '');\n"
	"// windowEx.dll's additions to Window (window frame handling on Windows): stand-ins for\n"
	"// the members Window does not have (one it has natively can throw when read off the class)\n"
	"function tvp3dvnLacks(name) { try { return typeof Window[name] == 'undefined'; } catch(e) { return false; } }\n"
	"{\n"
	"	var noop = function() {};\n"
	"	var names = ['registerExEvent', 'minimize', 'maximize', 'showRestore', 'resetWindowIcon',\n"
	"		'setWindowIcon', 'focusMenuByKey', 'setOverlayBitmap', 'setMessageHook', 'bringTo',\n"
	"		'setDisableIME'];\n"
	"	for(var i = 0; i < names.count; i++) if(tvp3dvnLacks(names[i])) Window[names[i]] = noop;\n"
	"	var rect = function() { return %[ x:0, y:0, w:width, h:height ]; };\n"
	"	if(tvp3dvnLacks('getNotificationNum')) Window.getNotificationNum = function(name) { return 0; };\n"
	"	if(tvp3dvnLacks('getWindowRect')) Window.getWindowRect = rect;\n"
	"	if(tvp3dvnLacks('getClientRect')) Window.getClientRect = rect;\n"
	"	if(tvp3dvnLacks('getNormalRect')) Window.getNormalRect = rect;\n"
	"	var flags = ['maximized', false, 'minimized', false, 'maximizeBox', true, 'minimizeBox', true,\n"
	"		'disableResize', false, 'disableMove', false, 'exSystemMenu', void];\n"
	"	for(var i = 0; i < flags.count; i += 2) if(tvp3dvnLacks(flags[i])) Window[flags[i]] = flags[i + 1];\n"
	"	// KiriKiri 2's drawing device constants (dialogs pick the simplest drawer), the window\n"
	"	// handle and layeredwindow.dll's function (a transparent window on Windows): the dialog\n"
	"	// then shows its layers as an ordinary window\n"
	"	if(tvp3dvnLacks('PassThroughDrawDevice'))\n"
	"		Window.PassThroughDrawDevice = %[ dtNone:0, dtDrawDib:1, dtDBGDI:2, dtDBDD:3, dtDBD3D:4 ];\n"
	"	if(tvp3dvnLacks('HWND')) Window.HWND = 0;\n"
	"}\n"
	"if(typeof global.layeredwindow == 'undefined') global.layeredwindow = function() {};\n"
	"// windowEx.dll's monitor queries (games check a saved window position is still on screen):\n"
	"// one monitor, the whole screen\n"
	"function tvp3dvnMonitor() { var w = System.screenWidth, h = System.screenHeight;\n"
	"	return %[ x:0, y:0, w:w, h:h, primary:true, monitor:%[ x:0, y:0, w:w, h:h ], work:%[ x:0, y:0, w:w, h:h ] ]; }\n"
	"if(typeof System.getDisplayMonitors == 'undefined') System.getDisplayMonitors = function() { return [ tvp3dvnMonitor() ]; };\n"
	"if(typeof System.getMonitorInfo == 'undefined') System.getMonitorInfo = function() { return tvp3dvnMonitor(); };\n"
	"// 3DVN's start request: 3dvn-start.ks in the save folder (written by 3DVN to continue one\n"
	"// of its saves here; it removes the file when the engine exits) runs once the game waits\n"
	"// on its first screen (title) for the player\n"
	"if(Storages.isExistentStorage(System.dataPath + '3dvn-start.ks'))\n"
	"{\n"
	"	global.tvp3dvnStart = new Timer(function() {\n"
	"		try {\n"
	"			if(typeof global.kag == 'undefined' || global.kag === null || !isvalid global.kag) return;\n"
	"			var c = kag.conductor;\n"
	"			if(c === void || c.status != c.mStop) return;\n"
	"			if(c.curStorage == '' || Storages.extractStorageName(c.curStorage) != 'title.ks') return;\n"
	"			tvp3dvnStart.enabled = false;\n"
	"			Debug.message('(3DVN) start request: ' + System.dataPath + '3dvn-start.ks');\n"
	"			kag.process(System.dataPath + '3dvn-start.ks', '*start');\n"
	"		} catch(e) { tvp3dvnStart.enabled = false; Debug.message('(3DVN) start request failed: ' + e.message); }\n"
	"	}, '');\n"
	"	tvp3dvnStart.interval = 500;\n"
	"	tvp3dvnStart.enabled = true;\n"
	"}\n"
	"{\n"
	"}\n";

//---------------------------------------------------------------------------
// Remote / controller in KAG games (run with the prelude; it waits for the game's KAG window,
// global.kag). The Android app (KiriKiriInput.java) sends Back / Menu / B / START as Android's
// Back key, VK_BROWSER_BACK here (in a yes / no dialog the engine makes it Esc: "No"), the
// D-pad as the arrow keys and A as Enter. Keys reach Window.onKeyDown (wrapped here) first and
// then, whatever it does, the focused layer (or the focus moves: see FocusDirection3dvn).
//
//  - Back with -backkey=escape (a game whose Esc is its menu / back, Fate/hollow ataraxia): Esc.
//  - Back: the game's "back / menu", a right click where nothing is: the top middle of the
//    picture (where G-Senjou's own first.ks sends clicks from outside the picture). In the
//    game KAG's right click (G-Senjou: Config), in its screens they back out (Config, Save /
//    Load, backlog). With the text hidden: shows it again (G-Senjou ignores the right click
//    then). Esc stays the game's own key (G-Senjou: "Exit the game?").
//  - The D-pad in the game (no focused layer): buttons that only take the mouse (G-Senjou's
//    button bar, focusable = false) join the focus chain while the D-pad is on them; A / Enter
//    presses the focused one, then the focus leaves the bar (Enter reads on again), as do Back,
//    another key or a click.
//  - G-Senjou's Save / Load screen opened with a key: a slot is focused (the game leaves none):
//    on Load the quick save when it is the newest save, so A loads it at once; else the game's
//    own choice, the newest save's slot (on its page), or the page's first.
//---------------------------------------------------------------------------
static const char TVP3dvnPadScript[] = R"TJS(
var tvp3dvnPad = %[ bar:[], keyUsed:false, saveloadPatched:false ];
function tvp3dvnPadPos(lay)
{
	// lay's top left in its window's primary layer
	var x = 0, y = 0;
	for(var l = lay; l !== null && l.parent !== null; l = l.parent) { x += l.left; y += l.top; }
	return [x, y];
}
function tvp3dvnPadBack(w)
{
	var x = w.primaryLayer.width \ 2, y = 1;
	var lay = w.primaryLayer.getLayerAt(x, y);
	if(typeof w.historyLayer != 'undefined' && w.historyLayer !== null && w.historyLayer.visible)
	{
		// the backlog (KAG's history layer): its own right click (G-Senjou's has a title on top)
		lay = w.historyLayer;
	}
	else if(typeof w.messageLayerHiding != 'undefined' && w.messageLayerHiding &&
		typeof w.showMessageLayerByUser != 'undefined' &&
		!(typeof w.configShowing != 'undefined' && w.configShowing) &&
		!(typeof w.saveloadShowing != 'undefined' && w.saveloadShowing))
	{
		// the text hidden by the player: back
		w.showMessageLayerByUser();
		return;
	}
	if(lay === null || lay === void) return;
	var p = tvp3dvnPadPos(lay);
	lay.onMouseDown(x - p[0], y - p[1], mbRight, 0);
}
function tvp3dvnPadBarFind(lay, out)
{
	if(!lay.visible) return;
	if(!lay.focusable && lay.nodeEnabled && lay.hitThreshold < 256 &&
		lay instanceof 'CustomButtonLayerBase') out.add(lay);
	var c = lay.children;
	for(var i = 0; i < c.count; i++) tvp3dvnPadBarFind(c[i], out);
}
function tvp3dvnPadEnter(w)
{
	// before the layers get the arrow: the mouse-only buttons join the focus chain, and the
	// arrow then focuses one of them (the first or the last)
	if(typeof global.CustomButtonLayerBase == 'undefined') return;
	var bar = [];
	tvp3dvnPadBarFind(w.primaryLayer, bar);
	for(var i = 0; i < bar.count; i++) { bar[i].focusable = true; bar[i].joinFocusChain = true; }
	tvp3dvnPad.bar = bar;
}
function tvp3dvnPadLeave(w)
{
	var bar = tvp3dvnPad.bar;
	tvp3dvnPad.bar = [];
	if(bar.find(w.focusedLayer) >= 0) w.focusedLayer = null;
	for(var i = 0; i < bar.count; i++) if(isvalid bar[i]) bar[i].focusable = false;
}
function tvp3dvnPadSlotFocus(sl)
{
	// G-Senjou's save / load screen ends its fade in with no focused slot (fadeFinish): with a
	// key in use, the slot its onShow picks (the newest save's, else the first) is focused
	// again; on Load the quick save instead, when it is the newest save
	try {
		if(!tvp3dvnPad.keyUsed || !sl.visible) return;
		sl.onShow();
		if(sl.state != 1 || typeof global.defQuickSaveNum == 'undefined') return;
		var dates = kag.bookMarkDates, q = defQuickSaveNum;
		if(dates[q] === void || dates[q] == '') return;
		var n = sf.newest_save;
		if(n !== void && dates[n] !== void && dates[n] > dates[q]) return;
		var items = sl.saveDataItems;
		for(var i = 0; i < items.count; i++)
			if(items[i].num == q) { kag.focusedLayer = items[i]; break; }
	} catch(e) { Debug.message('(3DVN) save / load focus: ' + e.message); }
}
function tvp3dvnPadPatchSaveLoad()
{
	if(tvp3dvnPad.saveloadPatched || typeof global.SaveLoad_object == 'undefined') return;
	var sl = global.SaveLoad_object.saveload;
	if(sl === void || sl === null || typeof sl.fadeFinish == 'undefined' ||
		typeof sl.onShow == 'undefined' || typeof sl.saveDataItems == 'undefined') return;
	tvp3dvnPad.saveloadPatched = true;
	tvp3dvnPad.faded = sl.fadeFinish;   // (TJS functions see no outer locals: kept here)
	sl.fadeFinish = function() { tvp3dvnPad.faded(...); tvp3dvnPadSlotFocus(this); } incontextof sl;
}
function tvp3dvnPadInstall(w)
{
	var pad = tvp3dvnPad;
	pad.window = w;
	pad.backIsEscape = System.getArgument('-backkey') == 'escape';
	pad.down = w.onKeyDown;
	pad.up = w.onKeyUp;
	pad.mouse = w.onMouseDown;
	pad.leaveLater = new Timer(function() {
		tvp3dvnPad.leaveLater.enabled = false;
		tvp3dvnPadLeave(tvp3dvnPad.window);
	}, '');
	pad.leaveLater.interval = 1;
	w.onKeyDown = function(key, shift)
	{
		var pad = tvp3dvnPad;
		try {
			pad.keyUsed = true;
			tvp3dvnPadPatchSaveLoad();
			var arrow = key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN;
			if(key == 0xA6 && pad.backIsEscape)
				key = VK_ESCAPE;   // -backkey=escape: the game's own Esc (Fate/hollow ataraxia: menu, back out)
			else if(key == 0xA6)   // VK_BROWSER_BACK: Android's Back
			{
				if(pad.bar.count) tvp3dvnPadLeave(this); else tvp3dvnPadBack(this);
				return;
			}
			if(arrow && !(shift & (ssShift | ssAlt | ssCtrl)) && focusedLayer === null && !pad.bar.count)
				tvp3dvnPadEnter(this);
			else if(pad.bar.count && !arrow && key != VK_RETURN && key != VK_SPACE)
				tvp3dvnPadLeave(this);
		} catch(e) { Debug.message('(3DVN) remote / controller keys: ' + e.message); }
		pad.down(key, shift);
	} incontextof w;
	w.onKeyUp = function(key, shift)
	{
		tvp3dvnPad.up(...);
		// after the focused button has had the key up (it presses on key up)
		if(tvp3dvnPad.bar.count && (key == VK_RETURN || key == VK_SPACE)) tvp3dvnPad.leaveLater.enabled = true;
	} incontextof w;
	w.onMouseDown = function()
	{
		tvp3dvnPad.keyUsed = false;
		if(tvp3dvnPad.bar.count) tvp3dvnPadLeave(this);
		tvp3dvnPad.mouse(...);
	} incontextof w;
	Debug.message('(3DVN) remote / controller keys ready');
}
var tvp3dvnPadWait = new Timer(function() {
	try {
		if(typeof global.kag == 'undefined' || global.kag === null || !isvalid global.kag) return;
		if(typeof kag.conductor == 'undefined') return;   // not a KAG window
		tvp3dvnPadWait.enabled = false;
		tvp3dvnPadInstall(kag);
	} catch(e) { tvp3dvnPadWait.enabled = false; Debug.message('(3DVN) remote / controller keys: ' + e.message); }
}, '');
tvp3dvnPadWait.interval = 200;
tvp3dvnPadWait.enabled = true;
)TJS";

//---------------------------------------------------------------------------
// The game's menu bar (KAG games; run with the prelude): KiriKiri 2 on Windows shows the
// window's menu (Window.menu, MenuItem objects: the prelude's stand-in keeps them, Kirikiri SDL2
// has no menu bar). F10 (Windows' menu bar key) shows it here as a list over the game, one level
// at a time: Fate/hollow ataraxia's English patch has its options only there (Patch > Censor,
// Voice, Vita Additions, Options). Mouse / touch: a row opens its submenu or does what the item
// does (its onClick, as a click in the menu bar; the list then closes), a right click or the
// title row goes back a level. Keys: up / down, Enter / right, Esc / left / BackSpace back;
// F10 closes. Captions as the game gives them (its translation), without the "&" accelerators.
//---------------------------------------------------------------------------
static const char TVP3dvnMenuBarScript[] = R"TJS(
class Tvp3dvnMenuBar extends Layer
{
	var win, path, rows = [], sel = -1, rowH, panelX, panelW, panelY, lastFocus;

	function Tvp3dvnMenuBar(w)
	{
		super.Layer(w, w.primaryLayer);
		win = w;
		name = '3DVN menu bar';
		type = ltAlpha;
		setSize(w.primaryLayer.width, w.primaryLayer.height);
		absolute = 9000000;
		hitType = htMask;
		hitThreshold = 0;
		focusable = true;
		var ja = System.getArgument('-3dvn-deffontja');
		if(ja !== void && ja != '') font.face = ja;
		lastFocus = w.focusedLayer;
		path = [w.menu];
		visible = true;
		build();
		focus();
	}
	function caption(item)
	{
		// "Censor &H content", "Very Short(&1)", "&Console\tShift+F4": the text shown
		var s = item.caption, out = '';
		var tab = s.indexOf('\t');
		if(tab >= 0) s = s.substring(0, tab);
		for(var i = 0; i < s.length; i++)
		{
			var c = s[i];
			if(c == '(' && i + 3 < s.length + 1 && s[i + 1] == '&' && s[i + 3] == ')') { i += 3; continue; }
			if(c == '&') { if(i + 1 < s.length && s[i + 1] == '&') { out += '&'; i++; } continue; }
			out += c;
		}
		return out;
	}
	function build()
	{
		var menu = path[path.count - 1];
		rows = [];
		for(var i = 0; i < menu.children.count; i++)
		{
			var c = menu.children[i];
			if(!c.visible) continue;
			if(c.caption == '-') { if(rows.count && rows[rows.count - 1] !== void) rows.add(void); continue; }
			rows.add(c);
		}
		if(rows.count && rows[rows.count - 1] === void) rows.count = rows.count - 1;
		sel = -1;
		for(var i = 0; i < rows.count; i++) if(selectable(i)) { sel = i; break; }
		draw();
	}
	function selectable(i) { return i >= 0 && i < rows.count && rows[i] !== void && rows[i].enabled; }
	function title()
	{
		if(path.count == 1) return 'Menu';
		var t = '';
		for(var i = 1; i < path.count; i++) t += (i > 1 ? ' > ' : '') + caption(path[i]);
		return t;
	}
	function draw()
	{
		var W = width, H = height, k = H / 600;
		fillRect(0, 0, W, H, 0xa0000000);
		var n = rows.count + 1;
		rowH = (int)(34 * k);
		if(n * rowH > H - 20 * k) rowH = (int)((H - 20 * k) / n);
		font.height = (int)(rowH * 0.56);
		panelW = (int)(W * 0.62);
		panelX = (W - panelW) \ 2;
		panelY = (H - n * rowH) \ 2;
		fillRect(panelX, panelY, panelW, n * rowH, 0xf0202838);
		fillRect(panelX, panelY, panelW, rowH, 0xff3a4a6a);
		var pad = (int)(rowH * 0.45), ty = (rowH - font.height) \ 2;
		drawText(panelX + pad, panelY + ty, (path.count > 1 ? '< ' : '') + title(), 0xffffff);
		var close = 'F10 / Esc';
		drawText(panelX + panelW - pad - font.getTextWidth(close), panelY + ty, close, 0x9fb0d0);
		for(var i = 0; i < rows.count; i++)
		{
			var y = panelY + (i + 1) * rowH, it = rows[i];
			if(it === void) { fillRect(panelX + pad, y + rowH \ 2, panelW - 2 * pad, 1, 0xff606880); continue; }
			if(i == sel) fillRect(panelX + 2, y + 1, panelW - 4, rowH - 2, 0xff4a6aa0);
			var col = it.enabled ? 0xffffff : 0x707890;
			// check box (radio items: a round-ish mark), drawn: fonts may lack the symbols
			var b = (int)(font.height * 0.7), bx = panelX + pad, by = y + (rowH - b) \ 2;
			if(it.checked)
			{
				if(it.radio) fillRect(bx + b \ 5, by + b \ 5, b - 2 * (b \ 5), b - 2 * (b \ 5), 0xff000000 | col);
				else
				{
					fillRect(bx, by, b, 2, 0xff000000 | col); fillRect(bx, by + b - 2, b, 2, 0xff000000 | col);
					fillRect(bx, by, 2, b, 0xff000000 | col); fillRect(bx + b - 2, by, 2, b, 0xff000000 | col);
					fillRect(bx + 4, by + 4, b - 8, b - 8, 0xff000000 | col);
				}
			}
			drawText(bx + b + pad \ 2, y + ty, caption(it), col);
			if(it.children.count) drawText(panelX + panelW - pad - font.getTextWidth('>'), y + ty, '>', col);
		}
		update();
	}
	function rowAt(y)
	{
		if(rowH === void || y < panelY) return -2;
		var r = (int)((y - panelY) / rowH) - 1;
		return r < rows.count ? r : -2;
	}
	function close()
	{
		var w = win, f = lastFocus;
		global.tvp3dvnMenuBarShown = void;
		invalidate this;
		try { if(f !== null && f !== void && isvalid f && f.visible) f.focus(); else w.focusedLayer = null; } catch(e) {}
	}
	function back()
	{
		if(path.count > 1)
		{
			var from = path[path.count - 1];
			path.count = path.count - 1;
			build();
			var i = rows.find(from);   // the submenu left: selected again
			if(i >= 0 && selectable(i)) { sel = i; draw(); }
		}
		else close();
	}
	function activate(i)
	{
		if(i == -1) { back(); return; }
		if(!selectable(i)) return;
		var it = rows[i];
		if(it.children.count) { path.add(it); build(); return; }
		close();
		try { it.onClick(); } catch(e) { Debug.message('(3DVN) menu bar: ' + it.caption + ': ' + e.message); }
	}
	function move(d)
	{
		for(var j = 1; j <= rows.count; j++)
		{
			var i = (sel + d * j + rows.count * 4) % rows.count;
			if(selectable(i)) { sel = i; draw(); return; }
		}
	}
	function onKeyDown(key, shift, process)
	{
		if(key == VK_UP) move(-1);
		else if(key == VK_DOWN) move(1);
		else if(key == VK_RETURN || key == VK_SPACE || key == VK_RIGHT) { if(key != VK_RIGHT || (selectable(sel) && rows[sel].children.count)) activate(sel); }
		else if(key == VK_ESCAPE || key == VK_LEFT || key == VK_BACK || key == 0xA6) back();   // 0xA6: Android's Back
		// F10: the window's key hook below (the engine gives the focused layer the key too)
	}
	function onKeyUp() {}
	function onKeyPress() {}
	function onMouseMove(x, y, shift)
	{
		var r = rowAt(y);
		if(x >= panelX && x < panelX + panelW && selectable(r) && r != sel) { sel = r; draw(); }
	}
	function onMouseDown(x, y, button, shift)
	{
		if(button == mbRight) { back(); return; }
		if(button != mbLeft) return;
		var r = rowAt(y);
		if(x < panelX || x >= panelX + panelW || r == -2) { close(); return; }
		activate(r);
	}
	function onMouseUp() {}
	function onMouseWheel() {}
	function onClick() {}
	function onDoubleClick() {}
}
global.tvp3dvnMenuBarShown = void;
function tvp3dvnMenuBarHas(m)
{
	for(var i = 0; i < m.children.count; i++) if(m.children[i].visible && m.children[i].caption != '-') return true;
	return false;
}
// opens the menu bar's list (F10, or a call: tvp3dvnMenuBarOpen(kag))
function tvp3dvnMenuBarOpen(w)
{
	if(tvp3dvnMenuBarShown !== void && isvalid tvp3dvnMenuBarShown) { tvp3dvnMenuBarShown.close(); return; }
	if(typeof w.menu == 'undefined' || !tvp3dvnMenuBarHas(w.menu)) return;
	global.tvp3dvnMenuBarShown = new Tvp3dvnMenuBar(w);
}
var tvp3dvnMenuBarWait = new Timer(function() {
	try {
		if(typeof global.kag == 'undefined' || global.kag === null || !isvalid global.kag) return;
		if(typeof kag.conductor == 'undefined') return;   // not a KAG window
		tvp3dvnMenuBarWait.enabled = false;
		global.tvp3dvnMenuBarKey = kag.onKeyDown;
		kag.onKeyDown = function(key, shift)
		{
			if(key == VK_F10 && !(shift & (ssShift | ssAlt | ssCtrl)))
			{
				try { tvp3dvnMenuBarOpen(this); } catch(e) { Debug.message('(3DVN) menu bar: ' + e.message); }
				return;
			}
			// the list shown: keys are its own (the engine passes them to it, the focused layer)
			if(tvp3dvnMenuBarShown !== void && isvalid tvp3dvnMenuBarShown) return;
			tvp3dvnMenuBarKey(...);
		} incontextof kag;
	} catch(e) { tvp3dvnMenuBarWait.enabled = false; Debug.message('(3DVN) menu bar: ' + e.message); }
}, '');
tvp3dvnMenuBarWait.interval = 200;
tvp3dvnMenuBarWait.enabled = true;
)TJS";

//---------------------------------------------------------------------------
// KAG windows with Kirikiri Z's zoom / fullscreen code (ZOOM_WINDOW: Fate/hollow ataraxia's
// English patch on Kirikiri Z): their fullScreen setter refuses a second change until an idle
// AsyncTrigger (screenModeChangedTrigger) has run screenModeChanged. Kirikiroid2, which the
// patch targets, never leaves full screen, so it never meets that; here the patch's wide movie
// in full screen (fullScreen = false, setInnerSize, fullScreen = true: the Vita opening)
// stopped the game with "Cant set fullScreen, changed trigger not completed". The trigger is
// replaced by one that runs screenModeChanged at once (what the idle event would do next).
//---------------------------------------------------------------------------
static const char TVP3dvnScreenModeScript[] = R"TJS(
var tvp3dvnScreenModeWait = new Timer(function() {
	try {
		if(typeof global.kag == 'undefined' || global.kag === null || !isvalid global.kag) return;
		if(typeof kag.conductor == 'undefined') return;   // not a KAG window
		tvp3dvnScreenModeWait.enabled = false;
		if(typeof kag.screenModeChanged == 'undefined') return;
		var old = typeof kag.screenModeChangedTrigger != 'undefined' ? kag.screenModeChangedTrigger : void;
		var t = %[ cached:true, mode:atmAtIdle, trigged:false, maximize:void, resetIcon:void, callResize:void, windowPos:void, win:kag ];
		t.trigger = function() { if(this.trigged) this.win.screenModeChanged(); } incontextof t;
		kag.screenModeChangedTrigger = t;
		if(old !== void && old instanceof 'AsyncTrigger') { try { kag.remove(old); } catch(e) {} invalidate old; }
		Debug.message('(3DVN) screen mode changes: done at once (ZOOM_WINDOW fullScreen)');
	} catch(e) { tvp3dvnScreenModeWait.enabled = false; Debug.message('(3DVN) screen mode trigger: ' + e.message); }
}, '');
tvp3dvnScreenModeWait.interval = 200;
tvp3dvnScreenModeWait.enabled = true;
)TJS";

//---------------------------------------------------------------------------
// A click in auto mode reads on at once (KAG games; run with the prelude, it waits for the
// game's KAG window). With G-Senjou's "Cancel automode by left click" off
// (sysAutoModeClickNoStop true) its onPrimaryClick only completes the line being typed: during
// auto mode's pause at [l] / [p] (showLineBreak / showPageBreak return autoModeLineWait /
// autoModePageWait, the conductor's timer runs) a click did nothing useful. Here it ends the
// pause and the next line or page follows, auto mode staying on; the pause at a full page
// (showPageBreakAndClear, whose click handler leaves auto mode) ends as on its timeout. Mouse,
// touch, Enter / space and the remote's or controller's A all come here (KAG's primary
// click). Anything else (auto off, skipping, the option on, hooks) goes to the game's own.
// The window's onPrimaryClick and showLineBreak are wrapped on the KAG window object once
// the game made it (its class methods, override.tjs included, are final by then).
//---------------------------------------------------------------------------
static const char TVP3dvnAutoClickScript[] = R"TJS(
var tvp3dvnAutoClick = %[];
function tvp3dvnAutoClickOn(w)
{
	// auto mode with "Cancel automode by left click" off
	return w.autoMode && typeof global.sysAutoModeClickNoStop != 'undefined' && global.sysAutoModeClickNoStop;
}
function tvp3dvnAutoClickHandled(w)
{
	if(!tvp3dvnAutoClickOn(w) || w.skipMode || w.messageLayerHiding) return false;
	if(typeof w.leftClickHook != 'undefined' && w.leftClickHook.count) return false;
	var c = w.conductor;
	if(c.status == c.mRun && !c.inProcessing && c.timerEnabled && c.timer.enabled &&
		c.timer.interval > 0 && (c.lastTagName == 'l' || c.lastTagName == 'p'))
	{
		// auto mode's pause after [l] / [p]: the next tag now
		w.clickCount++;
		c.run();
		return true;
	}
	if(c.status == c.mWait && c.waitUntil.click !== void && c.waitUntil.timeout !== void)
	{
		// a timed wait that a click may end: as its timeout (the full page's click leaves auto)
		w.clickCount++;
		c.timeOutTimer.enabled = false;
		c.trigger('timeout');
		return true;
	}
	return false;
}
function tvp3dvnAutoClickInstall(w)
{
	tvp3dvnAutoClick.click = w.onPrimaryClick;
	w.onPrimaryClick = function()
	{
		try { if(tvp3dvnAutoClickHandled(this)) return; }
		catch(e) { Debug.message('(3DVN) auto mode click: ' + e.message); }
		tvp3dvnAutoClick.click(...);
	} incontextof w;
	// a click while the line is typed completes it (the game's skipToClick, skipMode 1); KAG
	// ends that at [l] only outside auto mode, so in auto mode the next lines were shown at
	// once (and their voice waits skipped) up to the page's end: ended at [l] here too
	tvp3dvnAutoClick.lineBreak = w.showLineBreak;
	w.showLineBreak = function()
	{
		if(skipMode == 1 && tvp3dvnAutoClickOn(this)) cancelSkip();
		return tvp3dvnAutoClick.lineBreak(...);
	} incontextof w;
}
var tvp3dvnAutoClickWait = new Timer(function() {
	try {
		if(typeof global.kag == 'undefined' || global.kag === null || !isvalid global.kag) return;
		tvp3dvnAutoClickWait.enabled = false;
		if(typeof kag.conductor == 'undefined' || typeof kag.onPrimaryClick == 'undefined' ||
			typeof kag.showLineBreak == 'undefined' || typeof kag.cancelSkip == 'undefined') return;
		tvp3dvnAutoClickInstall(kag);
	} catch(e) { tvp3dvnAutoClickWait.enabled = false; Debug.message('(3DVN) auto mode click: ' + e.message); }
}, '');
tvp3dvnAutoClickWait.interval = 200;
tvp3dvnAutoClickWait.enabled = true;
)TJS";

// -plugindir=DIR, -fontfile=FILE (local paths, from the Android app) as storage names for the
// prelude: -3dvn-plugindir, -3dvn-fontfile
static void TVP3dvnStorageArgument(const tjs_char *in, const tjs_char *out, bool folder)
{
	tTJSVariant value;
	if (!TVPGetCommandLine(in, &value)) return;
	ttstr path = value;
	if (folder && path.GetLen() && path[path.GetLen() - 1] != TJS_W('/')) path += TJS_W("/");
	TVPSetCommandLine(out, TVPNormalizeStorageName(path));
}

void TVP3dvnRunPrelude()
{
	// a cxdec.tpm-protected game: its archives decrypted from here on (CxDec3dvn.cpp)
	extern void TVP3dvnCxdecInit();
	TVP3dvnCxdecInit();
	// else archives protected by a checksum XOR (G-Senjou's Steam release, sys.tpm): XorDec3dvn.cpp
	extern void TVP3dvnXorDecInit();
	TVP3dvnXorDecInit();
	// next to the engine unless given (System.exePath is the game's folder: see SystemImpl.cpp)
	TVPSetCommandLine(TJS_W("-3dvn-plugindir"), TVPGetAppPath());
	TVPSetCommandLine(TJS_W("-3dvn-fontfile"), TVPGetAppPath() + TJS_W("font.ttf"));
	TVP3dvnStorageArgument(TJS_W("-plugindir"), TJS_W("-3dvn-plugindir"), true);
	TVPSetCommandLine(TJS_W("-3dvn-fontfileja"), TVPGetAppPath() + TJS_W("font-ja.otf"));
	TVP3dvnStorageArgument(TJS_W("-fontfile"), TJS_W("-3dvn-fontfile"), false);
	TVP3dvnStorageArgument(TJS_W("-fontfileja"), TJS_W("-3dvn-fontfileja"), false);
	extern void TVP3dvnRegisterFileFunctions();   // Kr2Plugins3dvn.cpp: Storages.fstat, dirlist ...
	TVP3dvnRegisterFileFunctions();
	extern void TVP3dvnRegisterLayeredWindow();   // layeredwindow.dll's function, built in (Layered3dvn.cpp)
	TVP3dvnRegisterLayeredWindow();
	TVPExecuteScript(ttstr(TVP3dvnPrelude), ttstr(TJS_W("3dvn-prelude.tjs")), 0);
	TVPExecuteScript(ttstr(TVP3dvnPadScript), ttstr(TJS_W("3dvn-pad.tjs")), 0);
	TVPExecuteScript(ttstr(TVP3dvnAutoClickScript), ttstr(TJS_W("3dvn-autoclick.tjs")), 0);
	TVPExecuteScript(ttstr(TVP3dvnMenuBarScript), ttstr(TJS_W("3dvn-menubar.tjs")), 0);
	TVPExecuteScript(ttstr(TVP3dvnScreenModeScript), ttstr(TJS_W("3dvn-screenmode.tjs")), 0);
	TVPAddLog(TJS_W("(3DVN) compatibility prelude loaded"));
	extern void TVP3dvnStartTestEval();   // test aid: -3dvn-test-eval (Movie3dvn.cpp), armed at start
	TVP3dvnStartTestEval();
}
