// 3DVN additions to Kirikiri SDL2: built-in stand-ins for the Windows plugins that
// KiriKiri 2 games link (Plugins.link("wuvorbis.dll") and so on), so commercial games such as
// G-Senjou no Maou start without their DLLs.
//
//   wuvorbis.dll      Ogg Vorbis music and voices: a wave decoder built on stb_vorbis
//   windowEx.dll, layeredwindow.dll, MenuFocus.dll, fftgraph.dll, kagexopt.dll
//                     Windows window handling: nothing to do here
//   extrans.dll, layerExImage.dll
//                     transitions and image effects, built in (Effects3dvn.cpp)
//   krmovie.dll       stand-in for now (no movie)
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

// Returns true when the plugin is handled here (built in, or a stand-in).
bool TVP3dvnBuiltinPlugin(const ttstr &name)
{
	std::string key = TVP3dvnPluginKey(name);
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
	"	var caption = '', checked = false, enabled = true, visible = true, group = 0;\n"
	"	var radio = false, shortcut = '', children = [], parent, owner;\n"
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
	// next to the engine unless given (System.exePath is the game's folder: see SystemImpl.cpp)
	TVPSetCommandLine(TJS_W("-3dvn-plugindir"), TVPGetAppPath());
	TVPSetCommandLine(TJS_W("-3dvn-fontfile"), TVPGetAppPath() + TJS_W("font.ttf"));
	TVP3dvnStorageArgument(TJS_W("-plugindir"), TJS_W("-3dvn-plugindir"), true);
	TVP3dvnStorageArgument(TJS_W("-fontfile"), TJS_W("-3dvn-fontfile"), false);
	TVPExecuteScript(ttstr(TVP3dvnPrelude), ttstr(TJS_W("3dvn-prelude.tjs")), 0);
	TVPAddLog(TJS_W("(3DVN) compatibility prelude loaded"));
}
