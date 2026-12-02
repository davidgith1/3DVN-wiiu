// 3DVN: layeredwindow.dll, built in. On Windows a KiriKiri 2 game hands it a layer's pixels
// (with alpha) and the plugin shows them as its window's picture, with per-pixel transparency:
// G-Senjou's Yes / No dialog (CustomYesNoDialog.tjs) piles its box and text into a layer,
// flips it (a Windows DIB is bottom-up) and calls layeredwindow(HWND, buffer, pitch, w, h). The
// window's own picture is only a light grey background.
//
// Here the picture is kept (straight alpha, top row first) and the dialog's window shows it, blended
// over what the main window shows beneath it (patches/krkrsdl2-dialogs.patch: LayeredUnderlay3dvn):
// SDL windows are opaque, the desktop would do that blend on Windows.

#include "tjsCommHead.h"
#include "ScriptMgnIntf.h"
#include "DebugIntf.h"
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

std::vector<uint32_t> Pixels;
int W = 0, H = 0;
unsigned Serial = 0;

class LayeredWindowFunction : public tTJSNativeFunction
{
protected:
	tjs_error Process(tTJSVariant *result, tjs_int numparams, tTJSVariant **param, iTJSDispatch2 *)
	{
		if (result) result->Clear();
		if (numparams < 5) return TJS_S_OK;   // (the game calls it with all five)
		const uint8_t *buf = reinterpret_cast<const uint8_t *>((tjs_intptr_t)(tTVInteger)*param[1]);
		tjs_int pitch = (tjs_int)*param[2], w = (tjs_int)*param[3], h = (tjs_int)*param[4];
		if (!buf || w <= 0 || h <= 0 || w > 8192 || h > 8192) return TJS_S_OK;
		Pixels.resize((size_t)w * h);
		// the layer was flipped for a bottom-up DIB: its last row is the picture's top
		for (tjs_int y = 0; y < h; y++)
			memcpy(&Pixels[(size_t)y * w], buf + (tjs_intptr_t)(h - 1 - y) * pitch, (size_t)w * 4);
		W = w; H = h;
		Serial++;
		return TJS_S_OK;
	}
};

} // namespace

// The last picture handed to layeredwindow when it is w x h (nullptr if none)
const uint32_t *TVP3dvnLayeredImage(int w, int h, unsigned *serial)
{
	if (W != w || H != h || Pixels.empty()) return nullptr;
	if (serial) *serial = Serial;
	return Pixels.data();
}

// global.layeredwindow (before the prelude, whose no-op stand-in is then not made)
void TVP3dvnRegisterLayeredWindow()
{
	iTJSDispatch2 *global = TVPGetScriptDispatch();
	if (!global) return;
	iTJSDispatch2 *f = new LayeredWindowFunction();
	tTJSVariant v(f, nullptr);
	f->Release();
	global->PropSet(TJS_MEMBERENSURE, TJS_W("layeredwindow"), nullptr, &v, global);
	global->Release();
}
