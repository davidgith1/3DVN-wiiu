// 3DVN: full-screen transitions drawn on the GPU.
//
// KiriKiri computes every step of a transition on the CPU: the layer in transition (with KAG,
// the primary layer, "fore.base", with its children) and its source (the back page) are composed,
// blended by the transition handler, and the whole frame is uploaded to the window's texture. On
// a weak CPU (Nvidia Shield) that is most of a frame's time.
//
// When the transition's layer is the whole window's picture (the primary layer, or an opaque layer
// filling it through opaque parents that fill theirs with nothing visible above: G-Senjou's
// "fore.base" under its own primary layer), with children, of a kind drawn here (crossfade,
// universal with its rule image, extrans's mosaic), and nothing else in the window changes while
// it runs, the two pictures are taken once (what the handler would blend:
// the layer's and the source's composed caches) and uploaded as textures; each step only advances
// the handler (StartProcess / EndProcess with the engine's own tick, so its timing, the end and
// onTransitionCompleted are the engine's) and the window draws the step with a shader that does
// the handler's arithmetic exactly (s1 + floor((s2 - s1) * opa / 256) per channel, the rule
// table of TVPInitUnivTransBlendTable, the mosaic's blocks), at the game's size into a render
// target that is then scaled like the normal picture.
//
// Anything else stays on the CPU: other layers' transitions, a transition without children,
// other methods, layer types with alpha, a window without OpenGL / OpenGL ES 2. When anything
// else in the window is drawn during a GPU transition (an animation, text, a click), that step
// and the rest of the transition go back to the CPU, from the whole frame. When a transition
// ends, the whole frame is composed again by the engine (the end state as before).
//
// Without OpenGL (the Wii U's GX2 renderer, SDL's software renderer) the same steps are drawn
// with SDL's renderer API instead of a shader ("SDL drawing"): the two pictures as textures, the
// source drawn over the layer's picture with an alpha: for a crossfade the texture's alpha
// modulation (no work per step on the CPU), for universal the rule turned into the source's
// alpha channel by a table each step (one pass over the pixels, then an upload). The GPU's blend
// rounds as it does (s1 + (s2 - s1) * a / 255), not as the handler (floor of / 256): a step can
// differ from the CPU's by a level or so per channel; the end state is the engine's again.
// Mosaic stays on the CPU there.
//
// -gputrans=no turns it off. KRKR_LOG=1 or -gputranslog=yes (on Android: logcat) logs per
// transition: GPU or CPU (and why), frames and the main thread's CPU time. KRKR_GPUTRANS_CHECK=1
// or -gputranscheck=yes compares every GPU step with the handler's own CPU result (read back),
// and the window's pictures before and after with the captured ones.

#include "tjsCommHead.h"
#include "LayerIntf.h"
#include "LayerManager.h"
#include "LayerBitmapIntf.h"
#include "LayerTreeOwner.h"
#include "WindowIntf.h"
#include "TransIntf.h"
#include "SysInitIntf.h"
#include "drawable.h"
#include <SDL.h>
#include <vector>
#include <string>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <algorithm>
#include <cmath>

void TVP3dvnPeekTrans(iTVPDivisibleTransHandler *h, bool universal, tjs_int &phase, tjs_int &phasemax,
	tTVPLayerType &type, tjs_int &vague, iTVPScanLineProvider *&rule);   // TransIntf.cpp (patched)
void TVP3dvnPeekMosaic(iTVPDivisibleTransHandler *h, tjs_int &bs, tjs_int &ofsx, tjs_int &ofsy,
	tjs_int &ratio);   // Effects3dvn.cpp

namespace {

enum Kind { kNone, kCrossfade, kUniversal, kMosaic };

bool Enabled()
{
	static int on = -1;
	if (on < 0)
	{
		tTJSVariant v;
		on = (TVPGetCommandLine(TJS_W("-gputrans"), &v) && ttstr(v) == TJS_W("no")) ? 0 : 1;
	}
	return on == 1;
}

bool Option(const tjs_char *name)   // -name=yes
{
	tTJSVariant v;
	return TVPGetCommandLine(name, &v) && ttstr(v) == TJS_W("yes");
}

bool Log()
{
	static int l = -1;
	if (l < 0) l = (getenv("KRKR_LOG") != nullptr || Option(TJS_W("-gputranslog"))) ? 1 : 0;
	return l == 1;
}

// the log: stderr, or on Android logcat (tag SDL; stderr goes nowhere there)
void Say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
#if defined(__ANDROID__)
	SDL_LogMessageV(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_INFO, fmt, ap);
#else
	vfprintf(stderr, fmt, ap);
#endif
	va_end(ap);
}

double ThreadCpuMs()
{
#if defined(CLOCK_THREAD_CPUTIME_ID)
	struct timespec ts;
	if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0) return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
#endif
	return 0;
}

struct State
{
	tTJSNI_BaseLayer *layer = nullptr;   // the layer in transition, covering the window
	tTJSNI_BaseLayer *primary = nullptr; // its window's primary layer
	Kind kind = kNone;
	std::string method;
	bool active = false;                 // its steps are drawn on the GPU
	bool gaveUp = false;                 // the rest of it stays on the CPU
	std::string why;                     // (why)
	iTVPLayerTreeOwner *owner = nullptr; // its window
	tjs_int w = 0, h = 0;
	std::vector<tjs_uint32> pix1, pix2, rule;   // top row first
	bool upload = false;                 // new pictures for the textures
	bool dirty = false;                  // a step not drawn yet
	Uint32 lastPresent = 0;
	// the step: shader mode 0 crossfade, 1 universal, 2 universal (switch), 3 mosaic
	int mode = 0;
	float opa = 0, phase = 0, vague = 1, bs = 2, ofsx = 0, ofsy = 0;
	// statistics
	Uint32 startTicks = 0;
	double startCpu = 0;
	int cpuSteps = 0, gpuSteps = 0, recaptures = 0;
	double composeMs = 0, gpuMs = 0;          // the engine composing a step; our step and drawing
	std::vector<tTJSNI_BaseLayer *> clear;   // visible layers above it that add nothing (at the start)
	// a small part of the window the engine composes itself during the transition (a layer
	// above it that started drawing: G-Senjou's BGM title at the top right), shown over the
	// GPU's picture from the engine's; composed again by the engine at every step
	tTVPRect overlay = tTVPRect(0, 0, 0, 0);
} S;

// (KRKR_GPUTRANS_CHECK) after a GPU transition: the next picture of that window, against its "after" picture
struct EndCheck { const void *owner = nullptr; std::string method; std::vector<tjs_uint32> pix; tjs_int w = 0, h = 0; unsigned after = 0; } E;
unsigned Compositions = 0;   // of the windows' pictures (by the engine)
Uint64 ComposeStart = 0;     // of the transition's last composition, until the window's next beat

double Ms(Uint64 from) { return (SDL_GetPerformanceCounter() - from) * 1000.0 / SDL_GetPerformanceFrequency(); }
bool Checking()
{
	static int c = -1;
	if (c < 0) c = (getenv("KRKR_GPUTRANS_CHECK") != nullptr || Option(TJS_W("-gputranscheck"))) ? 1 : 0;
	return c == 1;
}

// a window picture (SDL surface, 32 bits) against one of ours: largest / average channel difference
void ComparePicture(const char *what, SDL_Surface *surf, const std::vector<tjs_uint32> &pix, tjs_int w, tjs_int h)
{
	if (!surf || surf->w != w || surf->h != h || surf->format->BytesPerPixel != 4 || pix.size() != (size_t)w * h) return;
	int maxd = 0;
	double sum = 0;
	for (tjs_int y = 0; y < h; y++)
	{
		const tjs_uint32 *row = (const tjs_uint32 *)((const unsigned char *)surf->pixels + (size_t)y * surf->pitch);
		for (tjs_int x = 0; x < w; x++)
		{
			tjs_uint32 a = row[x], b = pix[(size_t)y * w + x];
			for (int sh = 0; sh < 24; sh += 8)
			{
				int d = abs((int)((a >> sh) & 0xff) - (int)((b >> sh) & 0xff));
				if (d > maxd) maxd = d;
				sum += d;
			}
		}
	}
	Say("(3DVN) gputrans check: %s: max %d, avg %.4f\n", what, maxd, sum / ((double)w * h * 3));
}

bool GLFailed = false;   // the GPU drawing failed once: transitions stay on the CPU
bool SdlDrawing = false; // the window's renderer is not GL: steps drawn with SDL's renderer API

} // namespace

// the parts that read the layer's private members (tTVP3dvnGpuTrans is its friend)
struct tTVP3dvnGpuTrans::Impl
{
	static void GiveUp(const char *why);
	static const char *Covering(tTJSNI_BaseLayer *l, bool start);
	static bool AddsNothing(tTJSNI_BaseLayer *o);
	static const char *NotEligible(tTJSNI_BaseLayer *l);
	static bool Capture(tTJSNI_BaseLayer *l);
	static bool Step(tTJSNI_BaseLayer *l);
	static bool Reference(std::vector<tjs_uint32> &out);
};
using Impl = tTVP3dvnGpuTrans::Impl;

void Impl::GiveUp(const char *why)
{
	if (S.gaveUp) return;
	S.gaveUp = true;
	S.why = why;
	if (S.active)
	{
		S.active = false;
		// the window's picture is from before the GPU steps: the whole frame is composed again
		tTJSNI_BaseLayer *l = S.layer;
		if (l && l->Manager) l->Manager->AddUpdateRegion(tTVPRect(0, 0, S.w, S.h));
		if (Log()) Say("(3DVN) gputrans: %s back on the CPU: %s\n", S.method.c_str(), why);
	}
}

// whether the layer is the window's whole picture: the primary layer, or an opaque layer that fills
// it through opaque parents that fill theirs, with nothing visible drawn after it ("" when it is)
// a visible layer whose pixels change nothing under them: no opacity, or (alpha / additive alpha
// types) all pixels zero, and the same for its visible children
bool Impl::AddsNothing(tTJSNI_BaseLayer *o)
{
	if (o->Opacity == 0) return true;
	if (o->DisplayType != ltAlpha && o->DisplayType != ltAddAlpha) return false;
	if (o->MainImage)
	{
		tjs_int w = o->MainImage->GetWidth(), h = o->MainImage->GetHeight();
		tjs_uint32 mask = o->DisplayType == ltAlpha ? 0xff000000u : 0xffffffffu;
		for (tjs_int y = 0; y < h; y++)
		{
			const tjs_uint32 *p = (const tjs_uint32 *)o->MainImage->GetScanLine(y);
			for (tjs_int x = 0; x < w; x++) if (p[x] & mask) return false;
		}
	}
	for (tjs_uint i = 0; i < o->GetCount(); i++)
	{
		tTJSNI_BaseLayer *c = o->GetChildren(i);
		if (c && c->Visible && !AddsNothing(c)) return false;
	}
	return true;
}

// start: at the transition's start (layers above that add nothing are remembered); later steps
// accept only those (any drawing in them is seen as drawing in the window)
const char *Impl::Covering(tTJSNI_BaseLayer *l, bool start)
{
	if (!l->Manager || !l->Manager->GetLayerTreeOwner()) return "no window";
	tTJSNI_BaseLayer *p = l->Manager->GetPrimaryLayer();
	if (!p) return "no window";
	tjs_int w = p->Rect.get_width(), h = p->Rect.get_height();
	for (tTJSNI_BaseLayer *c = l; c != p; c = c->Parent)
	{
		tTJSNI_BaseLayer *par = c->Parent;
		if (!par) return "not in the window";
		if (!c->Visible) return "hidden";
		if (c->DisplayType != ltOpaque || c->Opacity != 255) return "layer type / opacity";
		if (c->Rect.left != 0 || c->Rect.top != 0 || c->Rect.get_width() != w || c->Rect.get_height() != h)
			return "not the whole window";
		tjs_uint order = c->GetOrderIndex();
		for (tjs_uint i = 0; i < par->GetCount(); i++)
		{
			tTJSNI_BaseLayer *o = par->GetChildren(i);
			if (o && o != c && o->Visible && o->GetOrderIndex() > order)
			{
				if (start && AddsNothing(o)) { S.clear.push_back(o); continue; }
				if (!start && std::find(S.clear.begin(), S.clear.end(), o) != S.clear.end()) continue;
				if (Log()) Say("(3DVN) gputrans: above: %s %d,%d %dx%d type %d opa %d\n", o->GetName().AsNarrowStdString().c_str(),
					(int)o->Rect.left, (int)o->Rect.top, (int)o->Rect.get_width(), (int)o->Rect.get_height(), (int)o->DisplayType, (int)o->Opacity);
				return "a layer above it";
			}
		}
	}
	if (l->DisplayType != ltOpaque || l->Opacity != 255) return "layer type / opacity";
	return "";
}

// what keeps this step on the CPU ("" when it can be drawn on the GPU)
const char *Impl::NotEligible(tTJSNI_BaseLayer *l)
{
	const char *why = Covering(l, false);
	if (*why) return why;
	if (l->Manager->GetPrimaryLayer() != S.primary) return "window";
	if (!l->DivisibleTransHandler || l->TransSelfUpdate) return "update type";
	if (!l->TransWithChildren) return "without children";
	if (!l->TransSrc || l->TransType != ttExchange) return "no source";
	if (l->Rect.get_width() != l->TransSrc->Rect.get_width() ||
		l->Rect.get_height() != l->TransSrc->Rect.get_height()) return "sizes";
	if ((S.kind == kMosaic) != (l->TransUpdateType == tutDivisible)) return "update type";
	return "";
}

static bool CopyBitmap(tTVPBaseBitmap *b, std::vector<tjs_uint32> &to, tjs_int w, tjs_int h)
{
	if (!b || (tjs_int)b->GetWidth() < w || (tjs_int)b->GetHeight() < h) return false;
	to.resize((size_t)w * h);
	for (tjs_int y = 0; y < h; y++)
		memcpy(&to[(size_t)y * w], b->GetScanLine(y), (size_t)w * 4);
	return true;
}

// the two pictures (and the rule image) the handler blends, as they are now
bool Impl::Capture(tTJSNI_BaseLayer *l)
{
	tjs_int w = l->Rect.get_width(), h = l->Rect.get_height();
	if (w <= 0 || h <= 0) return false;
	// the layer with its children, without the transition (as BeforeCompletion does for tutDivisible)
	l->InTransition = false;
	tTVPBaseBitmap *b1 = l->Complete();
	l->InTransition = true;
	if (!CopyBitmap(b1, S.pix1, w, h)) return false;
	if (!CopyBitmap(l->TransSrc->Complete(), S.pix2, w, h)) return false;
	S.rule.clear();
	if (S.kind == kUniversal)
	{
		tjs_int phase, phasemax, vague, rw = 0, rh = 0, pitch = 0;
		tTVPLayerType type;
		iTVPScanLineProvider *rule = nullptr;
		TVP3dvnPeekTrans(l->DivisibleTransHandler, true, phase, phasemax, type, vague, rule);
		if (!rule || TJS_FAILED(rule->GetWidth(&rw)) || TJS_FAILED(rule->GetHeight(&rh)) || rw < w || rh < h) return false;
		S.rule.resize((size_t)w * h);
		for (tjs_int y = 0; y < h; y++)
		{
			const tjs_uint8 *p = nullptr;
			if (TJS_FAILED(rule->GetScanLine(y, (const void **)&p)) || !p) return false;
			for (tjs_int x = 0; x < w; x++) S.rule[(size_t)y * w + x] = 0xff000000u | (p[x] * 0x010101u);
		}
	}
	S.w = w; S.h = h;
	S.owner = l->Manager->GetLayerTreeOwner();
	S.upload = true;
	return true;
}

// a picture in memory (top row first) for the handler's Process
class MemLines : public iTVPScanLineProvider
{
	tjs_uint32 *P; tjs_int W, H;
public:
	MemLines(tjs_uint32 *p, tjs_int w, tjs_int h) : P(p), W(w), H(h) {}
	tjs_error TJS_INTF_METHOD AddRef() { return TJS_S_OK; }
	tjs_error TJS_INTF_METHOD Release() { return TJS_S_OK; }
	tjs_error TJS_INTF_METHOD GetWidth(tjs_int *w) { *w = W; return TJS_S_OK; }
	tjs_error TJS_INTF_METHOD GetHeight(tjs_int *h) { *h = H; return TJS_S_OK; }
	tjs_error TJS_INTF_METHOD GetPixelFormat(tjs_int *bpp) { *bpp = 32; return TJS_S_OK; }
	tjs_error TJS_INTF_METHOD GetPitchBytes(tjs_int *pitch) { *pitch = W * 4; return TJS_S_OK; }
	tjs_error TJS_INTF_METHOD GetScanLine(tjs_int line, const void **l) { *l = P + (size_t)line * W; return TJS_S_OK; }
	tjs_error TJS_INTF_METHOD GetScanLineForWrite(tjs_int line, void **l) { *l = P + (size_t)line * W; return TJS_S_OK; }
};

// (KRKR_GPUTRANS_CHECK) this step as the handler computes it on the CPU, from the same pictures
bool Impl::Reference(std::vector<tjs_uint32> &out)
{
	tTJSNI_BaseLayer *l = S.layer;
	if (!l || !l->DivisibleTransHandler) return false;
	out.assign((size_t)S.w * S.h, 0);
	MemLines s1(S.pix1.data(), S.w, S.h), s2(S.pix2.data(), S.w, S.h), d(out.data(), S.w, S.h);
	tTVPDivisibleData data;
	data.Left = 0; data.Top = 0; data.Width = S.w; data.Height = S.h;
	data.Dest = &d; data.DestLeft = 0; data.DestTop = 0;
	data.Src1 = &s1; data.Src1Left = 0; data.Src1Top = 0;
	data.Src2 = &s2; data.Src2Left = 0; data.Src2Top = 0;
	if (TJS_FAILED(l->DivisibleTransHandler->Process(&data))) return false;
	if (data.Dest == &s1) out = S.pix1;
	else if (data.Dest == &s2) out = S.pix2;
	return true;
}

// the handler's state of this step -> the shader's; false: not drawable here
bool Impl::Step(tTJSNI_BaseLayer *l)
{
	iTVPDivisibleTransHandler *hd = l->DivisibleTransHandler;
	if (S.kind == kMosaic)
	{
		tjs_int bs, ox, oy, ratio;
		TVP3dvnPeekMosaic(hd, bs, ox, oy, ratio);
		if (bs < 1) return false;
		S.mode = 3; S.bs = (float)bs; S.ofsx = (float)ox; S.ofsy = (float)oy; S.opa = (float)ratio;
		return true;
	}
	tjs_int phase, phasemax, vague;
	tTVPLayerType type;
	iTVPScanLineProvider *rule;
	TVP3dvnPeekTrans(hd, S.kind == kUniversal, phase, phasemax, type, vague, rule);
	if (TVPIsTypeUsingAlpha(type) || TVPIsTypeUsingAddAlpha(type)) return false;   // other blend functions
	S.phase = (float)phase;
	if (phase <= 0) { S.mode = 0; S.opa = 0; }                  // Process: source 1 as it is
	else if (phase >= phasemax) { S.mode = 0; S.opa = 256; }    // source 2 as it is
	else if (S.kind == kCrossfade) { S.mode = 0; S.opa = (float)phase; }
	else
	{
		if (vague <= 0) return false;
		S.mode = vague >= 512 ? 1 : 2;
		S.vague = (float)vague;
	}
	return true;
}

// a region drawn in the window during a GPU transition: taken into the overlay (shown from the
// engine's picture) when the overlay stays a quarter of the picture at most; false: too big
static bool Absorb(const tTVPComplexRect &u)
{
	tTVPRect o = S.overlay;
	const tTVPRect &b = u.GetBound();
	if (o.is_empty()) o = b;
	else
	{
		if (b.left < o.left) o.left = b.left;
		if (b.top < o.top) o.top = b.top;
		if (b.right > o.right) o.right = b.right;
		if (b.bottom > o.bottom) o.bottom = b.bottom;
	}
	if ((tjs_int64)o.get_width() * o.get_height() * 4 > (tjs_int64)S.w * S.h) return false;
	S.overlay = o;
	return true;
}

void tTVP3dvnGpuTrans::Started(tTJSNI_BaseLayer *l, const ttstr &method)
{
	if (S.layer && S.layer != l && S.layer->InTransition) return;     // (another window's runs)
	std::vector<tTJSNI_BaseLayer *> clear;
	S.clear.swap(clear);
	const char *why = Impl::Covering(l, true);   // only a transition of the whole window
	S.clear.swap(clear);
	if (*why)
	{
		if (Log()) Say("(3DVN) gputrans: %s of a layer: CPU (%s)\n", method.AsNarrowStdString().c_str(), why);
		return;
	}
	S = State();
	S.clear.swap(clear);
	S.layer = l;
	S.primary = l->Manager->GetPrimaryLayer();
	S.method = method.AsNarrowStdString();
	if (method == TJS_W("crossfade")) S.kind = kCrossfade;
	else if (method == TJS_W("universal")) S.kind = kUniversal;
	else if (method == TJS_W("mosaic")) S.kind = kMosaic;
	S.startTicks = SDL_GetTicks();
	S.startCpu = ThreadCpuMs();
	if (!Enabled()) { S.gaveUp = true; S.why = "-gputrans=no"; }
	else if (S.kind == kNone) { S.gaveUp = true; S.why = "method"; }
	else if (GLFailed) { S.gaveUp = true; S.why = "no GPU drawing"; }
	else if (SdlDrawing && S.kind == kMosaic) { S.gaveUp = true; S.why = "mosaic (SDL drawing)"; }
}

bool tTVP3dvnGpuTrans::Tick(tTJSNI_BaseLayer *l)
{
	if (l != S.layer || S.gaveUp) return false;
	if (GLFailed) { Impl::GiveUp("no GPU drawing"); return false; }
	const char *why = Impl::NotEligible(l);
	if (*why) { Impl::GiveUp(why); return false; }
	// drawn since the last frame: in the window, or in the pictures (the source is hidden: its
	// changes only mark its cache, as the layer's own changes mark its)
	// (a small region: the overlay, see Absorb)
	bool others = l->Manager->GetUpdateRegionForCompletion().GetCount() != 0 &&
		!(S.active && Absorb(l->Manager->GetUpdateRegionForCompletion()));
	// 3DVN: drawing in the two pictures only (not elsewhere in the window: Fate/hollow ataraxia
	// draws into the back page, the source, during its crossfades): both taken again from their
	// caches (the engine composes only what changed) and uploaded, as the CPU path would blend the
	// pictures as they are now
	if (S.active && !others && (l->CacheRecalcRegion.GetCount() != 0 || l->TransSrc->CacheRecalcRegion.GetCount() != 0))
	{
		Uint64 tc = SDL_GetPerformanceCounter();
		if (!Impl::Capture(l)) { Impl::GiveUp("pictures"); return false; }
		S.recaptures++;
		S.gpuMs += Ms(tc);
	}
	if (!S.active)
	{
		if (others) return false;   // try again at the next step
		if (!Impl::Capture(l)) { Impl::GiveUp("pictures"); return false; }
		S.active = true;
		S.lastPresent = SDL_GetTicks();
		if (Log()) Say("(3DVN) gputrans: %s on the GPU (%dx%d)\n", S.method.c_str(), (int)S.w, (int)S.h);
	}
	else if (others)
	{
		if (Log())
		{
			const tTVPComplexRect &u = l->Manager->GetUpdateRegionForCompletion();
			tTVPRect b = u.GetCount() ? u.GetBound() : tTVPRect(0, 0, 0, 0);
			Say("(3DVN) gputrans: other drawing: window %d,%d-%d,%d (%d rects), layer %d, source %d\n",
				(int)b.left, (int)b.top, (int)b.right, (int)b.bottom, (int)u.GetCount(),
				(int)l->CacheRecalcRegion.GetCount(), (int)l->TransSrc->CacheRecalcRegion.GetCount());
		}
		Impl::GiveUp("other drawing during the transition");
		return false;
	}
	else if (SDL_GetTicks() - S.lastPresent > 300) { Impl::GiveUp("not presented"); return false; }

	// one step, as BeforeCompletion / AfterCompletion do it around a composition
	Uint64 t0 = SDL_GetPerformanceCounter();
	tjs_error er = l->DivisibleTransHandler->StartProcess(l->TransTick);
	if (er != TJS_S_TRUE) { l->StopTransitionByHandler(); return true; }
	if (!Impl::Step(l)) { Impl::GiveUp("blend type"); return false; }
	S.dirty = true;
	S.gpuMs += Ms(t0);
	er = l->DivisibleTransHandler->EndProcess();
	if (er != TJS_S_TRUE) { l->StopTransitionByHandler(); return true; }
	if (!S.overlay.is_empty()) l->Manager->AddUpdateRegion(S.overlay);   // (composed with this step)
	return true;
}

void tTVP3dvnGpuTrans::Stopping(tTJSNI_BaseLayer *l)
{
	if (l != S.layer) return;
	if (S.active && l->Manager)   // the end state is composed by the engine, the whole frame
		l->Manager->AddUpdateRegion(tTVPRect(0, 0, S.w, S.h));
	if (S.active && Checking())
	{
		E.owner = S.owner; E.method = S.method; E.pix = S.pix2; E.w = S.w; E.h = S.h; E.after = Compositions;
	}
	if (Log())
	{
		int steps = S.cpuSteps + S.gpuSteps;
		double cpu = ThreadCpuMs() - S.startCpu;
		Say("(3DVN) gputrans: %s done, %u ms, %d CPU + %d GPU frames, main thread CPU %.1f ms (%.2f ms/frame); "
			"composing %.2f ms/CPU frame, GPU step + drawing %.2f ms/GPU frame, pictures taken again %d times%s%s\n",
			S.method.c_str(), (unsigned)(SDL_GetTicks() - S.startTicks), S.cpuSteps, S.gpuSteps, cpu,
			steps ? cpu / steps : 0.0, S.cpuSteps ? S.composeMs / S.cpuSteps : 0.0, S.gpuSteps ? S.gpuMs / S.gpuSteps : 0.0, S.recaptures,
			S.why.empty() ? "" : ", CPU: ", S.why.c_str());
	}
	S.layer = nullptr;
	S.active = false;
	S.dirty = false;
}

void tTVP3dvnGpuTrans::Composing(tTJSNI_BaseLayer *primary)
{
	Compositions++;
	if (!S.layer || primary != S.primary) return;
	ComposeStart = SDL_GetPerformanceCounter();
	if (S.active && Log() && primary->Manager)
	{
		const tTVPComplexRect &u = primary->Manager->GetUpdateRegionForCompletion();
		tTVPRect b = u.GetCount() ? u.GetBound() : tTVPRect(0, 0, 0, 0);
		Say("(3DVN) gputrans: the window composed during it: %d,%d-%d,%d (%d rects)\n",
			(int)b.left, (int)b.top, (int)b.right, (int)b.bottom, (int)u.GetCount());
	}
	if (S.active && primary->Manager)
	{
		// a small part (a quarter of the picture at most, in all): composed by the engine and
		// shown over the GPU's picture (S.overlay); anything bigger: the CPU again
		const tTVPComplexRect &u = primary->Manager->GetUpdateRegionForCompletion();
		if (u.GetCount() != 0 && Absorb(u)) return;
	}
	if (S.active) Impl::GiveUp("other drawing during the transition");
	S.cpuSteps++;
}

//---------------------------------------------------------------------------
// drawing (the window's present, SDLApplication.cpp)
//---------------------------------------------------------------------------
namespace {

#if defined(_WIN32)
#define GT_APIENTRY __stdcall
#else
#define GT_APIENTRY
#endif
typedef unsigned int GTuint;
typedef int GTint;
typedef unsigned int GTenum;
typedef char GTchar;
enum : GTenum {
	GT_TRIANGLE_STRIP = 0x0005, GT_TEXTURE_2D = 0x0DE1, GT_FLOAT = 0x1406, GT_BLEND = 0x0BE2,
	GT_SCISSOR_TEST = 0x0C11, GT_VIEWPORT = 0x0BA2, GT_TEXTURE0 = 0x84C0, GT_ACTIVE_TEXTURE = 0x84E0,
	GT_TEXTURE_BINDING_2D = 0x8069, GT_ARRAY_BUFFER = 0x8892, GT_ARRAY_BUFFER_BINDING = 0x8894,
	GT_VERTEX_ATTRIB_ARRAY_ENABLED = 0x8622, GT_FRAGMENT_SHADER = 0x8B30, GT_VERTEX_SHADER = 0x8B31,
	GT_COMPILE_STATUS = 0x8B81, GT_LINK_STATUS = 0x8B82, GT_CURRENT_PROGRAM = 0x8B8D,
};

struct GL
{
	GTuint (GT_APIENTRY *CreateShader)(GTenum);
	void (GT_APIENTRY *ShaderSource)(GTuint, GTint, const GTchar *const *, const GTint *);
	void (GT_APIENTRY *CompileShader)(GTuint);
	void (GT_APIENTRY *GetShaderiv)(GTuint, GTenum, GTint *);
	void (GT_APIENTRY *GetShaderInfoLog)(GTuint, GTint, GTint *, GTchar *);
	GTuint (GT_APIENTRY *CreateProgram)();
	void (GT_APIENTRY *AttachShader)(GTuint, GTuint);
	void (GT_APIENTRY *BindAttribLocation)(GTuint, GTuint, const GTchar *);
	void (GT_APIENTRY *LinkProgram)(GTuint);
	void (GT_APIENTRY *GetProgramiv)(GTuint, GTenum, GTint *);
	void (GT_APIENTRY *GetProgramInfoLog)(GTuint, GTint, GTint *, GTchar *);
	void (GT_APIENTRY *UseProgram)(GTuint);
	GTint (GT_APIENTRY *GetUniformLocation)(GTuint, const GTchar *);
	void (GT_APIENTRY *Uniform1i)(GTint, GTint);
	void (GT_APIENTRY *Uniform1f)(GTint, float);
	void (GT_APIENTRY *Uniform2f)(GTint, float, float);
	void (GT_APIENTRY *Uniform4f)(GTint, float, float, float, float);
	void (GT_APIENTRY *ActiveTexture)(GTenum);
	void (GT_APIENTRY *BindTexture)(GTenum, GTuint);
	void (GT_APIENTRY *GetIntegerv)(GTenum, GTint *);
	unsigned char (GT_APIENTRY *IsEnabled)(GTenum);
	void (GT_APIENTRY *Enable)(GTenum);
	void (GT_APIENTRY *Disable)(GTenum);
	void (GT_APIENTRY *Viewport)(GTint, GTint, GTint, GTint);
	void (GT_APIENTRY *BindBuffer)(GTenum, GTuint);
	void (GT_APIENTRY *VertexAttribPointer)(GTuint, GTint, GTenum, unsigned char, GTint, const void *);
	void (GT_APIENTRY *EnableVertexAttribArray)(GTuint);
	void (GT_APIENTRY *DisableVertexAttribArray)(GTuint);
	void (GT_APIENTRY *GetVertexAttribiv)(GTuint, GTenum, GTint *);
	void (GT_APIENTRY *DrawArrays)(GTenum, GTint, GTint);
	GTenum (GT_APIENTRY *GetError)();
	void (GT_APIENTRY *ReadPixels)(GTint, GTint, GTint, GTint, GTenum, GTenum, void *);
	const unsigned char *(GT_APIENTRY *GetString)(GTenum);
} gl;

// the handler's arithmetic on bytes (0..255 in floats): s1 + floor((s2 - s1) * opa / 256) per channel
const char *FragmentSource =
	"#ifdef GL_ES\n"
	"#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
	"precision highp float;\n"
	"#else\n"
	"precision mediump float;\n"
	"#endif\n"
	"#endif\n"
	"uniform sampler2D s1, s2, rl;\n"
	"uniform vec2 size;     // the picture's size in pixels\n"
	"uniform vec2 texmax;   // texture coordinates of its far corner\n"
	"uniform float mode;    // 0 crossfade, 1 universal, 2 universal (switch), 3 mosaic\n"
	"uniform float opa, phase, vague;\n"
	"uniform vec4 mosaic;   // block size, offset x, y\n"
	"vec4 px(sampler2D t, vec2 p) { return floor(texture2D(t, (p + 0.5) / size * texmax) * 255.0 + 0.5); }\n"
	"vec4 blend(vec4 a, vec4 b, float o) { return a + floor(((b - a) * o + 0.5) / 256.0); }\n"
	"void main()\n"
	"{\n"
	"	vec2 p = floor(gl_FragCoord.xy);   // row 0 of the target is the picture's top row\n"
	"	vec4 c;\n"
	"	if (mode < 0.5) c = blend(px(s1, p), px(s2, p), opa);\n"
	"	else if (mode < 2.5)\n"
	"	{\n"
	"		float r = px(rl, p).r;\n"
	"		float lo = phase - vague;\n"
	"		float o = r < lo ? 255.0 : (r >= phase ? 0.0 : clamp(255.0 - floor(((r - lo) * 255.0 + 0.5) / vague), 0.0, 255.0));\n"
	"		vec4 a = px(s1, p), b = px(s2, p);\n"
	"		if (mode > 1.5 && r >= phase) c = a;\n"
	"		else if (mode > 1.5 && r < lo) c = b;\n"
	"		else c = blend(a, b, o);\n"
	"	}\n"
	"	else\n"
	"	{\n"
	"		vec2 m = floor((p - mosaic.yz + 0.5) / mosaic.x) * mosaic.x + mosaic.yz + floor(mosaic.x * 0.5);\n"
	"		m = clamp(m, vec2(0.0), size - 1.0);\n"
	"		c = blend(px(s1, m), px(s2, m), opa);\n"
	"	}\n"
	"	gl_FragColor = c / 255.0;\n"
	"}\n";

const char *VertexSource =
	"attribute vec2 pos;\n"
	"void main() { gl_Position = vec4(pos, 0.0, 1.0); }\n";

struct Renderer
{
	SDL_Renderer *ren = nullptr;
	bool es = false;
	GTuint prog = 0;
	GTint uS1, uS2, uRl, uSize, uTexmax, uMode, uOpa, uPhase, uVague, uMosaic;
	SDL_Texture *t1 = nullptr, *t2 = nullptr, *tr = nullptr, *target = nullptr;
	int tw = 0, th = 0;
	bool sdl = false;                  // SDL drawing (no GL): see the top of this file
	std::vector<tjs_uint32> stage;     // (SDL drawing) the source with the step's alpha
	int stagedFor = -1;                // (SDL drawing) what the source texture has: -1 none,
	                                   // 0 opaque (crossfade), 1 a universal step
} R;

bool Fail(const char *what)
{
	GLFailed = true;
	Say("(3DVN) gputrans: GPU drawing failed (%s): transitions on the CPU\n", what);
	return false;
}

template <class F> bool Load(F &f, const char *name)
{
	f = (F)SDL_GL_GetProcAddress(name);
	return f != nullptr;
}

GTuint Compile(GTenum type, const char *src, bool es)
{
	const char *parts[2] = { es ? "#version 100\n" : "#version 110\n", src };
	GTuint s = gl.CreateShader(type);
	gl.ShaderSource(s, 2, parts, nullptr);
	gl.CompileShader(s);
	GTint ok = 0;
	gl.GetShaderiv(s, GT_COMPILE_STATUS, &ok);
	if (!ok)
	{
		char buf[1024] = "";
		gl.GetShaderInfoLog(s, sizeof buf, nullptr, buf);
		Say("(3DVN) gputrans: shader: %s\n", buf);
		return 0;
	}
	return s;
}

// the renderer's GL objects are gone (Android, after the background): made again when needed
int SDLCALL DeviceReset(void *, SDL_Event *e)
{
	if (e->type == SDL_RENDER_DEVICE_RESET)
	{
		R = Renderer();   // (the old names are invalid: not deleted)
		S.upload = true;
	}
	return 0;
}

bool Init(SDL_Renderer *ren)
{
	if (R.ren == ren && R.prog) return true;
	static bool watching = false;
	if (!watching) { SDL_AddEventWatch(DeviceReset, nullptr); watching = true; }
	R = Renderer();
	SDL_RendererInfo info;
	if (SDL_GetRendererInfo(ren, &info) != 0 || !info.name) return Fail("renderer");
	bool es = strcmp(info.name, "opengles2") == 0;
	if (!es && strcmp(info.name, "opengl") != 0)
	{
		// 3DVN: SDL drawing (crossfade, universal) with this renderer's own blending
		if (!(info.flags & SDL_RENDERER_ACCELERATED) && strcmp(info.name, "software") != 0) return Fail(info.name);
		R.ren = ren;
		R.prog = 1;   // (ready)
		R.sdl = true;
		SdlDrawing = true;
		if (Log()) Say("(3DVN) gputrans: SDL drawing (%s)\n", info.name);
		return true;
	}
	if (!SDL_RenderTargetSupported(ren)) return Fail("render targets");
	bool ok = Load(gl.CreateShader, "glCreateShader") && Load(gl.ShaderSource, "glShaderSource") &&
		Load(gl.CompileShader, "glCompileShader") && Load(gl.GetShaderiv, "glGetShaderiv") &&
		Load(gl.GetShaderInfoLog, "glGetShaderInfoLog") && Load(gl.CreateProgram, "glCreateProgram") &&
		Load(gl.AttachShader, "glAttachShader") && Load(gl.BindAttribLocation, "glBindAttribLocation") &&
		Load(gl.LinkProgram, "glLinkProgram") && Load(gl.GetProgramiv, "glGetProgramiv") &&
		Load(gl.GetProgramInfoLog, "glGetProgramInfoLog") && Load(gl.UseProgram, "glUseProgram") &&
		Load(gl.GetUniformLocation, "glGetUniformLocation") && Load(gl.Uniform1i, "glUniform1i") &&
		Load(gl.Uniform1f, "glUniform1f") && Load(gl.Uniform2f, "glUniform2f") &&
		Load(gl.Uniform4f, "glUniform4f") && Load(gl.ActiveTexture, "glActiveTexture") &&
		Load(gl.BindTexture, "glBindTexture") && Load(gl.GetIntegerv, "glGetIntegerv") &&
		Load(gl.IsEnabled, "glIsEnabled") && Load(gl.Enable, "glEnable") && Load(gl.Disable, "glDisable") &&
		Load(gl.Viewport, "glViewport") && Load(gl.BindBuffer, "glBindBuffer") &&
		Load(gl.VertexAttribPointer, "glVertexAttribPointer") &&
		Load(gl.EnableVertexAttribArray, "glEnableVertexAttribArray") &&
		Load(gl.DisableVertexAttribArray, "glDisableVertexAttribArray") &&
		Load(gl.GetVertexAttribiv, "glGetVertexAttribiv") && Load(gl.DrawArrays, "glDrawArrays") &&
		Load(gl.GetError, "glGetError") && Load(gl.ReadPixels, "glReadPixels") && Load(gl.GetString, "glGetString");
	if (!ok) return Fail("GL functions");
	SDL_RenderFlush(ren);
	while (gl.GetError() != 0) {}
	GTint prev = 0;
	gl.GetIntegerv(GT_CURRENT_PROGRAM, &prev);
	GTuint vs = Compile(GT_VERTEX_SHADER, VertexSource, es), fs = Compile(GT_FRAGMENT_SHADER, FragmentSource, es);
	if (!vs || !fs) return Fail("shaders");
	GTuint p = gl.CreateProgram();
	gl.AttachShader(p, vs);
	gl.AttachShader(p, fs);
	gl.BindAttribLocation(p, 0, "pos");
	gl.LinkProgram(p);
	GTint linked = 0;
	gl.GetProgramiv(p, GT_LINK_STATUS, &linked);
	if (!linked)
	{
		char buf[1024] = "";
		gl.GetProgramInfoLog(p, sizeof buf, nullptr, buf);
		Say("(3DVN) gputrans: program: %s\n", buf);
		return Fail("program");
	}
	R.uS1 = gl.GetUniformLocation(p, "s1"); R.uS2 = gl.GetUniformLocation(p, "s2");
	R.uRl = gl.GetUniformLocation(p, "rl"); R.uSize = gl.GetUniformLocation(p, "size");
	R.uTexmax = gl.GetUniformLocation(p, "texmax"); R.uMode = gl.GetUniformLocation(p, "mode");
	R.uOpa = gl.GetUniformLocation(p, "opa"); R.uPhase = gl.GetUniformLocation(p, "phase");
	R.uVague = gl.GetUniformLocation(p, "vague"); R.uMosaic = gl.GetUniformLocation(p, "mosaic");
	gl.UseProgram(p);
	gl.Uniform1i(R.uS1, 0); gl.Uniform1i(R.uS2, 1); gl.Uniform1i(R.uRl, 2);
	gl.UseProgram((GTuint)prev);
	if (gl.GetError() != 0) return Fail("GL error");
	R.ren = ren;
	R.prog = p;
	R.es = es;
	if (Log())
	{
		const unsigned char *gr = gl.GetString(0x1F01 /* GL_RENDERER */);
		Say("(3DVN) gputrans: shaders ready (%s, %s)\n", info.name, gr ? (const char *)gr : "?");
	}
	return true;
}

bool Textures(SDL_Renderer *ren, int w, int h)
{
	if (R.t1 && R.tw == w && R.th == h) return true;
	for (SDL_Texture **t : { &R.t1, &R.t2, &R.tr, &R.target })
		if (*t) { SDL_DestroyTexture(*t); *t = nullptr; }
	R.t1 = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
	R.t2 = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
	R.tr = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
	R.target = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
	if (!R.t1 || !R.t2 || !R.tr || !R.target) return Fail("textures");
	for (SDL_Texture *t : { R.t1, R.t2, R.tr }) SDL_SetTextureScaleMode(t, SDL_ScaleModeNearest);
	SDL_SetTextureBlendMode(R.target, SDL_BLENDMODE_NONE);
	R.tw = w; R.th = h;
	return true;
}

// (KRKR_GPUTRANS_CHECK=1) the step just drawn against the handler's own CPU result: largest and
// average difference per colour channel, logged per step
void Check()
{
	static std::vector<unsigned char> got;
	static std::vector<tjs_uint32> want;
	got.resize((size_t)S.w * S.h * 4);
	gl.ReadPixels(0, 0, S.w, S.h, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, got.data());
	if (!Impl::Reference(want)) { Say("(3DVN) gputrans check: no reference\n"); return; }
	// GL ES: the bytes as uploaded (B, G, R, A); GL: the texture is BGRA, read as R, G, B, A
	int maxd = 0;
	double sum = 0;
	size_t differ = 0;
	for (size_t i = 0; i < want.size(); i++)
	{
		const unsigned char *g = &got[i * 4];
		tjs_uint32 w = want[i];
		int b = w & 0xff, gg = (w >> 8) & 0xff, r = (w >> 16) & 0xff;
		int d0 = abs((R.es ? g[0] : g[2]) - b), d1 = abs(g[1] - gg), d2 = abs((R.es ? g[2] : g[0]) - r);
		int m = d0 > d1 ? d0 : d1;
		if (d2 > m) m = d2;
		if (m > maxd) maxd = m;
		if (m) differ++;
		sum += d0 + d1 + d2;
	}
	Say("(3DVN) gputrans check: %s mode %d opa %g phase %g: max %d, avg %.4f, %u pixels differ\n",
		S.method.c_str(), S.mode, S.opa, S.phase, maxd, sum / (want.size() * 3.0), (unsigned)differ);
}

// the GL name of an SDL texture (bound and unbound through SDL, which then binds its own again)
GTuint Name(SDL_Texture *t, float &tw, float &th)
{
	GTint n = 0;
	gl.ActiveTexture(GT_TEXTURE0);
	if (SDL_GL_BindTexture(t, &tw, &th) != 0) return 0;
	gl.GetIntegerv(GT_TEXTURE_BINDING_2D, &n);
	SDL_GL_UnbindTexture(t);
	return (GTuint)n;
}

// the same choice as SDLApplication.cpp's TVP3dvnSharpScaling: sharp at exact multiples
void Scaling(SDL_Renderer *ren, SDL_Texture *t)
{
	int lw = 0, lh = 0, ow = 0, oh = 0;
	SDL_RenderGetLogicalSize(ren, &lw, &lh);
	if (lw <= 0 || lh <= 0 || SDL_GetRendererOutputSize(ren, &ow, &oh) != 0) return;
	int k = (ow / lw < oh / lh) ? ow / lw : oh / lh;
	bool exact = k >= 1 && (lw * k == ow || lh * k == oh);
	SDL_SetTextureScaleMode(t, exact ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
}

bool Draw(SDL_Renderer *ren)
{
	if (S.upload)
	{
		SDL_UpdateTexture(R.t1, nullptr, S.pix1.data(), S.w * 4);
		SDL_UpdateTexture(R.t2, nullptr, S.pix2.data(), S.w * 4);
		if (!S.rule.empty()) SDL_UpdateTexture(R.tr, nullptr, S.rule.data(), S.w * 4);
		S.upload = false;
	}
	float tw = 1, th = 1, dummy;
	GTuint n1 = Name(R.t1, tw, th), n2 = Name(R.t2, dummy, dummy), nr = Name(R.tr, dummy, dummy);
	if (!n1 || !n2 || !nr) return Fail("texture names");
	if (SDL_SetRenderTarget(ren, R.target) != 0) return Fail("render target");
	while (gl.GetError() != 0) {}

	GTint prog = 0, buf = 0, vp[4] = { 0, 0, 0, 0 }, attr0 = 0;
	gl.GetIntegerv(GT_CURRENT_PROGRAM, &prog);
	gl.GetIntegerv(GT_ARRAY_BUFFER_BINDING, &buf);
	gl.GetIntegerv(GT_VIEWPORT, vp);
	gl.GetVertexAttribiv(0, GT_VERTEX_ATTRIB_ARRAY_ENABLED, &attr0);
	bool blend = gl.IsEnabled(GT_BLEND), scissor = gl.IsEnabled(GT_SCISSOR_TEST);

	gl.Disable(GT_BLEND);
	gl.Disable(GT_SCISSOR_TEST);
	gl.Viewport(0, 0, S.w, S.h);
	gl.UseProgram(R.prog);
	gl.Uniform2f(R.uSize, (float)S.w, (float)S.h);
	gl.Uniform2f(R.uTexmax, tw, th);
	gl.Uniform1f(R.uMode, (float)S.mode);
	gl.Uniform1f(R.uOpa, S.opa);
	gl.Uniform1f(R.uPhase, S.phase);
	gl.Uniform1f(R.uVague, S.vague);
	gl.Uniform4f(R.uMosaic, S.bs, S.ofsx, S.ofsy, 0);
	gl.ActiveTexture(GT_TEXTURE0 + 2); gl.BindTexture(GT_TEXTURE_2D, nr);
	gl.ActiveTexture(GT_TEXTURE0 + 1); gl.BindTexture(GT_TEXTURE_2D, n2);
	gl.ActiveTexture(GT_TEXTURE0); gl.BindTexture(GT_TEXTURE_2D, n1);
	static const float quad[8] = { -1, -1, 1, -1, -1, 1, 1, 1 };
	gl.BindBuffer(GT_ARRAY_BUFFER, 0);
	gl.VertexAttribPointer(0, 2, GT_FLOAT, 0, 0, quad);
	gl.EnableVertexAttribArray(0);
	gl.DrawArrays(GT_TRIANGLE_STRIP, 0, 4);
	GTenum err = gl.GetError();
	if (Checking() && !err) Check();

	// back to SDL's state (it binds its textures again: they were unbound through SDL)
	if (!attr0) gl.DisableVertexAttribArray(0);
	gl.BindBuffer(GT_ARRAY_BUFFER, (GTuint)buf);
	gl.UseProgram((GTuint)prog);
	gl.ActiveTexture(GT_TEXTURE0 + 2); gl.BindTexture(GT_TEXTURE_2D, 0);
	gl.ActiveTexture(GT_TEXTURE0 + 1); gl.BindTexture(GT_TEXTURE_2D, 0);
	gl.ActiveTexture(GT_TEXTURE0); gl.BindTexture(GT_TEXTURE_2D, 0);
	if (blend) gl.Enable(GT_BLEND);
	if (scissor) gl.Enable(GT_SCISSOR_TEST);
	gl.Viewport(vp[0], vp[1], vp[2], vp[3]);
	SDL_SetRenderTarget(ren, nullptr);
	if (err != 0)
	{
		char b[32];
		snprintf(b, sizeof b, "GL error 0x%x", err);
		return Fail(b);
	}
	return true;
}

// (SDL drawing) the textures: the layer's picture and the source, both at the game's size
bool TexturesSdl(SDL_Renderer *ren, int w, int h)
{
	if (R.t1 && R.tw == w && R.th == h) return true;
	for (SDL_Texture **t : { &R.t1, &R.t2, &R.tr, &R.target })
		if (*t) { SDL_DestroyTexture(*t); *t = nullptr; }
	R.t1 = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
	R.t2 = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
	if (!R.t1 || !R.t2) return Fail("textures");
	SDL_SetTextureBlendMode(R.t1, SDL_BLENDMODE_NONE);
	SDL_SetTextureBlendMode(R.t2, SDL_BLENDMODE_BLEND);
	R.tw = w; R.th = h;
	R.stagedFor = -1;
	return true;
}

// (SDL drawing) the source texture for this step: opaque (crossfade: the alpha modulation does
// the step), or with the rule's alpha (universal: the table of the shader's arithmetic, per rule
// value: 255 where the source shows, 0 where the layer's picture still does)
void StageSdl()
{
	const size_t n = (size_t)S.w * S.h;
	R.stage.resize(n);
	if (S.mode == 0)
	{
		if (R.stagedFor == 0) return;
		for (size_t i = 0; i < n; i++) R.stage[i] = S.pix2[i] | 0xff000000u;
		R.stagedFor = 0;
	}
	else
	{
		tjs_uint32 tab[256];
		const float lo = S.phase - S.vague;
		for (int r = 0; r < 256; r++)
		{
			float o = r < lo ? 255.0f : (r >= S.phase ? 0.0f : 255.0f - floorf(((r - lo) * 255.0f + 0.5f) / S.vague));
			if (o < 0) o = 0;
			if (o > 255) o = 255;
			tab[r] = (tjs_uint32)o << 24;
		}
		const tjs_uint32 *rule = S.rule.data(), *p2 = S.pix2.data();
		tjs_uint32 *d = R.stage.data();
		for (size_t i = 0; i < n; i++) d[i] = (p2[i] & 0x00ffffffu) | tab[rule[i] & 0xff];
		R.stagedFor = 1;
	}
	SDL_UpdateTexture(R.t2, nullptr, R.stage.data(), S.w * 4);
}

// (SDL drawing) one step into the back buffer, scaled as the window's picture
void DrawSdl(SDL_Renderer *ren)
{
	if (S.upload)
	{
		SDL_UpdateTexture(R.t1, nullptr, S.pix1.data(), S.w * 4);
		R.stagedFor = -1;
		S.upload = false;
	}
	bool two = !(S.mode == 0 && S.opa <= 0);
	if (two) StageSdl();
	Scaling(ren, R.t1);
	Scaling(ren, R.t2);
	SDL_RenderCopy(ren, R.t1, nullptr, nullptr);
	if (two)
	{
		SDL_SetTextureAlphaMod(R.t2, S.mode == 0 ? (Uint8)(S.opa >= 255 ? 255 : S.opa) : 255);
		SDL_RenderCopy(ren, R.t2, nullptr, nullptr);
	}
}

// (SDL drawing, KRKR_GPUTRANS_CHECK=1) the step read back, against the handler's CPU result
void CheckSdl(SDL_Renderer *ren)
{
	int ow = 0, oh = 0;
	if (SDL_GetRendererOutputSize(ren, &ow, &oh) != 0 || ow != S.w || oh != S.h)
	{
		Say("(3DVN) gputrans check: output %dx%d is not the picture's size: not compared\n", ow, oh);
		return;
	}
	static std::vector<tjs_uint32> got, want;
	got.resize((size_t)S.w * S.h);
	if (SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ARGB8888, got.data(), S.w * 4) != 0 || !Impl::Reference(want))
	{
		Say("(3DVN) gputrans check: no read back / reference\n");
		return;
	}
	int maxd = 0;
	double sum = 0;
	size_t differ = 0;
	for (size_t i = 0; i < want.size(); i++)
	{
		int m = 0;
		for (int sh = 0; sh < 24; sh += 8)
		{
			int d = abs((int)((got[i] >> sh) & 0xff) - (int)((want[i] >> sh) & 0xff));
			sum += d;
			if (d > m) m = d;
		}
		if (m > maxd) maxd = m;
		if (m) differ++;
	}
	Say("(3DVN) gputrans check: %s (SDL drawing) mode %d opa %g phase %g: max %d, avg %.4f, %u pixels differ\n",
		S.method.c_str(), S.mode, S.opa, S.phase, maxd, sum / (want.size() * 3.0), (unsigned)differ);
}

// the engine's picture of the overlay (S.overlay) over the GPU's step: uploaded from the window's
// surface to its texture there and drawn at that place (in the game's coordinates)
void DrawOverlay(SDL_Renderer *ren, SDL_Texture *wintex, SDL_Surface *surf)
{
	if (S.overlay.is_empty() || !surf || !wintex) return;
	SDL_Rect r = { (int)S.overlay.left, (int)S.overlay.top, (int)S.overlay.get_width(), (int)S.overlay.get_height() };
	if (r.x < 0 || r.y < 0 || r.x + r.w > surf->w || r.y + r.h > surf->h) return;
	SDL_UpdateTexture(wintex, &r, (const Uint8 *)surf->pixels + r.y * surf->pitch + r.x * 4, surf->pitch);
	SDL_BlendMode bm;
	SDL_GetTextureBlendMode(wintex, &bm);
	SDL_SetTextureBlendMode(wintex, SDL_BLENDMODE_NONE);
	SDL_RenderCopy(ren, wintex, &r, &r);
	SDL_SetTextureBlendMode(wintex, bm);
}

} // namespace

// Called by the window every beat: draws the latest step of a GPU transition shown in this window.
// Returns true while such a transition runs (the window's own picture is then not shown).
bool TVP3dvnGpuTransPresent(SDL_Renderer *ren, SDL_Texture *wintex, SDL_Surface *surf, tTJSNI_BaseWindow *win, int passes)
{
	if (ComposeStart)   // the engine composed a step of the followed transition (and showed it) since the last beat
	{
		if (S.layer) S.composeMs += Ms(ComposeStart);
		ComposeStart = 0;
	}
	if (E.owner && win && E.owner == static_cast<iTVPLayerTreeOwner *>(win) && Compositions != E.after)
	{
		// the engine's first picture after a GPU transition (composed whole) against its "after" picture
		std::string what = E.method + ": end, the window's picture vs the transition's last";
		ComparePicture(what.c_str(), surf, E.pix, E.w, E.h);
		E = EndCheck();
	}
	if (!R.prog && !GLFailed && ren && Enabled() && win && win->IsMainWindow())
		Init(ren);   // the shaders ready before the first transition (no pause then)
	if (!S.active || !S.layer || !ren || !wintex || !win || S.owner != static_cast<iTVPLayerTreeOwner *>(win)) return false;
	if (!S.dirty) return true;
	int ww = 0, wh = 0;
	if (SDL_QueryTexture(wintex, nullptr, nullptr, &ww, &wh) != 0 || ww != S.w || wh != S.h)
	{
		Impl::GiveUp("window size");
		return false;
	}
	Uint64 t0 = SDL_GetPerformanceCounter();
	if (S.gpuSteps == 0 && Checking())   // the last picture drawn by the engine against our "before"
		ComparePicture((S.method + ": start, the window's picture vs the transition's first").c_str(), surf, S.pix1, S.w, S.h);
	if (!GLFailed && Init(ren) && R.sdl)
	{
		// 3DVN: SDL drawing (no GL)
		if (!TexturesSdl(ren, S.w, S.h)) { Impl::GiveUp("no GPU drawing"); return false; }
		SDL_Rect lr;
		SDL_RenderGetLogicalSize(ren, &lr.w, &lr.h);
		for (int pass = 0; pass < passes; pass++)
		{
			SDL_RenderSetLogicalSize(ren, 0, 0);
			SDL_RenderClear(ren);
			SDL_RenderSetLogicalSize(ren, lr.w, lr.h);
			DrawSdl(ren);
			if (pass == 0 && Checking()) CheckSdl(ren);
			DrawOverlay(ren, wintex, surf);
			if (pass == 0) SDL_RenderPresent(ren);
		}
		S.gpuMs += Ms(t0);
		S.dirty = false;
		S.lastPresent = SDL_GetTicks();
		S.gpuSteps++;
		return true;
	}
	if (GLFailed || !Init(ren) || !Textures(ren, S.w, S.h) || !Draw(ren))
	{
		Impl::GiveUp("no GPU drawing");
		return false;
	}
	Scaling(ren, R.target);
	S.gpuMs += Ms(t0);   // (presenting it is the same work as for the engine's picture)
	SDL_Rect lr;
	SDL_RenderGetLogicalSize(ren, &lr.w, &lr.h);
	for (int pass = 0; pass < passes; pass++)
	{
		SDL_RenderSetLogicalSize(ren, 0, 0);
		SDL_RenderFillRect(ren, nullptr);
		SDL_RenderSetLogicalSize(ren, lr.w, lr.h);
		SDL_RenderCopy(ren, R.target, nullptr, nullptr);
		DrawOverlay(ren, wintex, surf);
		if (pass == 0) SDL_RenderPresent(ren);
	}
	S.dirty = false;
	S.lastPresent = SDL_GetTicks();
	S.gpuSteps++;
	return true;
}
