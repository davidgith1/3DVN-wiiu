// 3DVN: games' text drawn at the screen's resolution instead of the game's.
//
// KiriKiri draws text into layer bitmaps at the game's size (e.g. 1280x720) and the whole picture
// is scaled to the screen, so text is soft (or blocky at exact multiples). Here every drawText is
// recorded as a "run" (its text, font, colours, shadow, and the pixels of the touched rectangle
// before and after). When the window is presented larger than the game:
//
//   1. each layer's runs are verified newest first: the layer's pixels must still be the run's
//      "after" pixels; then its "before" pixels are put back (in a scratch copy) and the next older
//      run is checked. Anything else that drew over a run (a clear, an image, a fill) makes it fail:
//      that run is forgotten and its text stays as the game drew it (scaled). No other drawing
//      operation needs to be intercepted. The unwound scratch copy is the layer without its text.
//   2. the text-free layers are swapped in for a moment and that part of the screen is composed
//      again (G); where G differs from the normal picture (F) the text is actually visible (a menu
//      or dialog above it hides it).
//   3. the screen shows G (scaled), and over it each run drawn again with KiriKiri's own text
//      renderer at the screen's size (font height, shadow width and offsets times the scale),
//      limited to where the text is visible, at the layer chain's opacity.
//
// Text that a game draws into one layer and then blends into another (KAG: a line layer blended
// into the message layer with operateRect) moves along with the pixels, as long as the blend of
// the text-free source leaves the destination unchanged (checked exactly). Transitions, cached
// layers and unusual layer types fall back to the scaled picture.
//
// -hirestext=no turns it off.

#include "tjsCommHead.h"
#include "LayerIntf.h"
#include "LayerManager.h"
#include "LayerBitmapIntf.h"
#include "ComplexRect.h"
#include "SysInitIntf.h"
#include "drawable.h"
#include <SDL.h>
#include <vector>
#include <map>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

struct Item   // one drawText call, in the layer's image coordinates
{
	tjs_int x, y;
	ttstr text;
	tTVPFont font;
	tjs_uint32 color;
	tjs_int opa;
	bool aa;
	tjs_int shlevel;
	tjs_uint32 shcolor;
	tjs_int shwidth, shofsx, shofsy;
	tTVPBBBltMethod tmet = bmAlphaOnAlpha;   // how the layer drew it (from its draw face)
	// or a blend over the text (a game tinting its text: operateRect of a colour onto it)
	bool blend = false;
	tTVPRect rect;                      // destination rectangle (image coordinates)
	std::vector<tjs_uint32> src;        // the source pixels blended there
	tTVPBBBltMethod met;
	bool hda;
	// when it happened (a drawText or a blend; one blend over several runs has one number), so
	// runs merged by a blend into another layer replay each event once, in order
	tjs_uint seq = 0;
};

tjs_uint Seq = 0;

struct Run
{
	tTVPRect box;                       // pixels it changed (image coordinates)
	std::vector<tjs_uint32> before, after;
	std::vector<Item> items;
	bool premul = false;                // the layer's pixels are premultiplied (add-alpha face)
	// drawn at the screen's scale (in the layer's pixel format), image coordinates times scale
	double cscale = 0;
	tjs_int cx0 = 0, cy0 = 0, cw = 0, ch = 0;
	std::vector<tjs_uint32> cpix;
};

struct LayerRuns
{
	std::vector<Run> runs;
	// from the last verification: the layer's pixels in ubox with all valid runs taken out
	tTVPRect ubox;
	std::vector<tjs_uint32> textfree;
};

std::map<tTJSNI_BaseLayer *, LayerRuns> Layers;

bool Log() { static int on = -1; if (on < 0) on = getenv("KRKR_LOG") ? 1 : 0; return on == 1; }

bool Enabled()
{
	static int on = -1;
	if (on < 0)
	{
		tTJSVariant v;
		on = (TVPGetCommandLine(TJS_W("-hirestext"), &v) && ttstr(v) == TJS_W("no")) ? 0 : 1;
	}
	return on == 1;
}

bool Inside(const tTVPRect &r, tjs_int w, tjs_int h)
{
	return r.left >= 0 && r.top >= 0 && r.right <= w && r.bottom <= h && r.left < r.right && r.top < r.bottom;
}

bool Contains(const tTVPRect &outer, const tTVPRect &r)
{
	return r.left >= outer.left && r.top >= outer.top && r.right <= outer.right && r.bottom <= outer.bottom;
}

void Unite(tTVPRect &u, const tTVPRect &r)
{
	if (u.is_empty()) { u = r; return; }
	u.left = std::min(u.left, r.left); u.top = std::min(u.top, r.top);
	u.right = std::max(u.right, r.right); u.bottom = std::max(u.bottom, r.bottom);
}

void ReadPatch(const tTVPBaseBitmap *b, const tTVPRect &r, std::vector<tjs_uint32> &out)
{
	tjs_int w = r.get_width();
	out.resize((size_t)w * r.get_height());
	for (tjs_int y = r.top; y < r.bottom; y++)
		memcpy(&out[(size_t)(y - r.top) * w], (const tjs_uint32 *)b->GetScanLine(y) + r.left, w * 4);
}

void WritePatch(tTVPBaseBitmap *b, const tTVPRect &r, const std::vector<tjs_uint32> &in)
{
	tjs_int w = r.get_width();
	for (tjs_int y = r.top; y < r.bottom; y++)
		memcpy((tjs_uint32 *)b->GetScanLineForWrite(y) + r.left, &in[(size_t)(y - r.top) * w], w * 4);
}

// sub-rectangle "r" of a patch covering "outer"
bool SubEquals(const std::vector<tjs_uint32> &patch, const tTVPRect &outer, const tTVPRect &r,
	const std::vector<tjs_uint32> &sub)
{
	tjs_int ow = outer.get_width(), w = r.get_width();
	for (tjs_int y = r.top; y < r.bottom; y++)
		if (memcmp(&patch[(size_t)(y - outer.top) * ow + (r.left - outer.left)],
				&sub[(size_t)(y - r.top) * w], w * 4)) return false;
	return true;
}

void SubWrite(std::vector<tjs_uint32> &patch, const tTVPRect &outer, const tTVPRect &r,
	const std::vector<tjs_uint32> &sub)
{
	tjs_int ow = outer.get_width(), w = r.get_width();
	for (tjs_int y = r.top; y < r.bottom; y++)
		memcpy(&patch[(size_t)(y - outer.top) * ow + (r.left - outer.left)],
			&sub[(size_t)(y - r.top) * w], w * 4);
}

// the pending drawText / blend (between Before* and After*)
struct Pending
{
	bool active = false;
	tTJSNI_BaseLayer *layer = nullptr;
	tTVPRect box;
	std::vector<tjs_uint32> before;
	std::vector<Item> items;   // blends: the source's items, moved to the destination
	tTVPRect itembox;          // blends: the destination rectangle the items cover
} Pend;

tjs_uint TotalRuns()
{
	tjs_uint n = 0;
	for (auto &l : Layers) n += (tjs_uint)l.second.runs.size();
	return n;
}

} // namespace

// the parts that read the layers' private members (a friend of tTJSNI_BaseLayer)
struct tTVP3dvnHires::Impl
{
	static bool Verify(tTJSNI_BaseLayer *l, LayerRuns &lr);
	static bool AnyTransition(tTJSNI_BaseLayer *l);
	static void Above(tTJSNI_BaseLayer *l, tjs_uint order, const tTVPRect &area, tTVPRect &r);
	static void Tint(tTJSNI_BaseLayer *dest, tjs_int dx, tjs_int dy, const tTVPBaseBitmap *src,
		const tTVPRect &rect, tTVPBBBltMethod met, tjs_int opa, bool hda);
	static bool Present(SDL_Renderer *ren, SDL_Texture *tex, SDL_Surface *surf, bool *full);
};

// Verifies a layer's runs (forgetting the ones drawn over) and computes its text-free pixels.
// Returns false (and forgets the layer) when it has no valid runs left.
bool tTVP3dvnHires::Impl::Verify(tTJSNI_BaseLayer *l, LayerRuns &lr)
{
	tTVPBaseBitmap *img = l->MainImage;
	if (!img) { lr.runs.clear(); return false; }
	tjs_int w = (tjs_int)img->GetWidth(), h = (tjs_int)img->GetHeight();
	tTVPRect u(0, 0, 0, 0);
	for (auto it = lr.runs.begin(); it != lr.runs.end(); )
	{
		if (!Inside(it->box, w, h)) { it = lr.runs.erase(it); continue; }
		Unite(u, it->box);
		++it;
	}
	if (lr.runs.empty()) return false;
	lr.ubox = u;
	ReadPatch(img, u, lr.textfree);
	std::vector<bool> ok(lr.runs.size());
	for (size_t i = lr.runs.size(); i-- > 0; )
	{
		Run &r = lr.runs[i];
		ok[i] = SubEquals(lr.textfree, u, r.box, r.after);
		if (ok[i]) SubWrite(lr.textfree, u, r.box, r.before);
	}
	size_t j = 0;
	for (size_t i = 0; i < lr.runs.size(); i++)
		if (ok[i]) { if (j != i) lr.runs[j] = std::move(lr.runs[i]); j++; }
	lr.runs.resize(j);
	return j > 0;
}

void tTVP3dvnHires::BeforeDrawText(tTJSNI_BaseLayer *l, tjs_int x, tjs_int y, const ttstr &text,
	tjs_int shwidth, tjs_int shofsx, tjs_int shofsy)
{
	Pend.active = false;
	if (!Enabled() || !l->MainImage || text.GetLen() == 0) return;
	const tTVPFont &f = l->MainImage->GetFont();
	if (f.Angle != 0 || (f.Face.GetLen() && f.Face[0] == TJS_W('@'))) return;   // rotated / vertical
	tjs_int fh = f.Height < 0 ? -f.Height : f.Height;
	tjs_int tw = l->MainImage->GetTextWidth(text);
	tjs_int pad = fh + std::abs(shwidth) + std::abs(shofsx) + std::abs(shofsy) + 4;
	tTVPRect r(x - pad, y - pad, x + tw + pad, y + fh * 3 + pad);
	tTVPRect clip = l->ClipRect;
	tjs_int w = (tjs_int)l->MainImage->GetWidth(), h = (tjs_int)l->MainImage->GetHeight();
	if (clip.left < 0) clip.left = 0;
	if (clip.top < 0) clip.top = 0;
	if (clip.right > w) clip.right = w;
	if (clip.bottom > h) clip.bottom = h;
	if (!TVPIntersectRect(&r, r, clip)) return;
	Pend.layer = l;
	Pend.box = r;
	ReadPatch(l->MainImage, r, Pend.before);
	Pend.active = true;
}

void tTVP3dvnHires::AfterDrawText(tTJSNI_BaseLayer *l, tjs_int x, tjs_int y, const ttstr &text,
	tjs_uint32 color, tjs_int opa, bool aa, tjs_int shlevel, tjs_uint32 shcolor, tjs_int shwidth,
	tjs_int shofsx, tjs_int shofsy, const tTVPComplexRect &changed)
{
	if (!Pend.active || Pend.layer != l) { Pend.active = false; return; }
	Pend.active = false;
	if (changed.GetCount() == 0) return;
	tTVPRect b = changed.GetBound();
	if (!Contains(Pend.box, b))
	{
		static bool told = false;
		if (Log() && !told) { fprintf(stderr, "(3DVN) hires text: drawText outside its estimate, left scaled\n"); told = true; }
		return;
	}
	Run run;
	run.box = b;
	run.before.resize((size_t)b.get_width() * b.get_height());
	{
		tjs_int pw = Pend.box.get_width(), w = b.get_width();
		for (tjs_int yy = b.top; yy < b.bottom; yy++)
			memcpy(&run.before[(size_t)(yy - b.top) * w],
				&Pend.before[(size_t)(yy - Pend.box.top) * pw + (b.left - Pend.box.left)], w * 4);
	}
	ReadPatch(l->MainImage, b, run.after);
	Item it;
	it.x = x; it.y = y; it.text = text; it.font = l->MainImage->GetFont();
	it.color = color; it.opa = opa; it.aa = aa; it.shlevel = shlevel; it.shcolor = shcolor;
	it.shwidth = shwidth; it.shofsx = shofsx; it.shofsy = shofsy;
	it.seq = ++Seq;
	// as tTJSNI_BaseLayer::DrawText chooses it
	it.tmet = l->DrawFace == dfAddAlpha ? bmAlphaOnAddAlpha : l->DrawFace == dfOpaque ? bmAlpha : bmAlphaOnAlpha;
	run.premul = l->DrawFace == dfAddAlpha;
	run.items.push_back(it);
	Layers[l].runs.push_back(std::move(run));
}

// Blends "src" (sw wide, covering srect) onto the part "o" of a patch covering "box", as Blt would
static void BltPatch(std::vector<tjs_uint32> &patch, const tTVPRect &box, const tTVPRect &o,
	const std::vector<tjs_uint32> &src, const tTVPRect &srect, tTVPBBBltMethod met, tjs_int opa, bool hda)
{
	tjs_int w = o.get_width(), h = o.get_height(), bw = box.get_width(), sw = srect.get_width();
	tTVPBaseBitmap d(w, h, 32), sb(w, h, 32);
	for (tjs_int y = 0; y < h; y++)
	{
		memcpy(d.GetScanLineForWrite(y), &patch[(size_t)(o.top - box.top + y) * bw + (o.left - box.left)], w * 4);
		memcpy(sb.GetScanLineForWrite(y), &src[(size_t)(o.top - srect.top + y) * sw + (o.left - srect.left)], w * 4);
	}
	d.Blt(0, 0, &sb, tTVPRect(0, 0, w, h), met, opa, hda);
	for (tjs_int y = 0; y < h; y++)
		memcpy(&patch[(size_t)(o.top - box.top + y) * bw + (o.left - box.left)], d.GetScanLine(y), w * 4);
}

// A blend onto text the layer already has (e.g. G-Senjou multiplies every character with the
// speaker's text colour): each pixel's result depends only on that pixel and the source pixel, so
// the runs' recorded pixels are blended the same way (verification stays exact), and the blend is
// recorded to be done again over the text at the screen's resolution.
void tTVP3dvnHires::Impl::Tint(tTJSNI_BaseLayer *dest, tjs_int dx, tjs_int dy, const tTVPBaseBitmap *src,
	const tTVPRect &rect, tTVPBBBltMethod met, tjs_int opa, bool hda)
{
	auto f = Layers.find(dest);
	if (f == Layers.end() || src == dest->MainImage) return;
	tTVPRect R(dx, dy, dx + rect.get_width(), dy + rect.get_height());
	std::vector<tjs_uint32> sp;
	bool any = false;
	tjs_uint seq = ++Seq;
	for (Run &r : f->second.runs)
	{
		tTVPRect o;
		if (!TVPIntersectRect(&o, r.box, R)) continue;
		if (!any) { ReadPatch(src, rect, sp); any = true; }
		BltPatch(r.before, r.box, o, sp, R, met, opa, hda);
		BltPatch(r.after, r.box, o, sp, R, met, opa, hda);
		Item it;
		it.blend = true; it.rect = R; it.src = sp; it.met = met; it.opa = opa; it.hda = hda;
		it.x = it.y = 0;
		it.seq = seq;
		r.items.push_back(std::move(it));
		r.cpix.clear(); r.cscale = 0;
	}
}

void tTVP3dvnHires::BeforeBlt(tTJSNI_BaseLayer *dest, tjs_int dx, tjs_int dy, const tTVPBaseBitmap *src,
	const tTVPRect &rect, tTVPBBBltMethod met, tjs_int opa, bool hda)
{
	Pend.active = false;
	if (!Enabled() || !dest->MainImage || !src || Layers.empty()) return;
	tTJSNI_BaseLayer *sl = nullptr;
	for (auto &e : Layers) if (e.first->MainImage == src) { sl = e.first; break; }
	if (!sl) { Impl::Tint(dest, dx, dy, src, rect, met, opa, hda); return; }
	LayerRuns &slr = Layers[sl];
	if (!Impl::Verify(sl, slr)) { Layers.erase(sl); Impl::Tint(dest, dx, dy, src, rect, met, opa, hda); return; }
	// the source's runs in the copied rectangle: all of them must be wholly inside
	tTVPRect gbox(0, 0, 0, 0);
	std::vector<const Run *> sel;
	for (auto &r : slr.runs)
	{
		if (!r.box.intersects_with(rect)) continue;
		if (!Contains(rect, r.box))
		{
			if (Log()) fprintf(stderr, "(3DVN) hires text: blend cuts through text, left scaled\n");
			return;
		}
		sel.push_back(&r);
		Unite(gbox, r.box);
	}
	if (sel.empty()) { if (sl != dest) Impl::Tint(dest, dx, dy, src, rect, met, opa, hda); return; }
	tjs_int ox = dx - rect.left, oy = dy - rect.top;
	tTVPRect dbox = gbox;
	dbox.add_offsets(ox, oy);
	tjs_int w = (tjs_int)dest->MainImage->GetWidth(), h = (tjs_int)dest->MainImage->GetHeight();
	if (!Inside(dbox, w, h)) return;
	// the blend of the text-free source must leave the destination as it was
	std::vector<tjs_uint32> srctf((size_t)gbox.get_width() * gbox.get_height());
	{
		tjs_int uw = slr.ubox.get_width(), gw = gbox.get_width();
		for (tjs_int y = gbox.top; y < gbox.bottom; y++)
			memcpy(&srctf[(size_t)(y - gbox.top) * gw],
				&slr.textfree[(size_t)(y - slr.ubox.top) * uw + (gbox.left - slr.ubox.left)], gw * 4);
	}
	ReadPatch(dest->MainImage, dbox, Pend.before);
	{
		tjs_int gw = gbox.get_width(), gh = gbox.get_height();
		tTVPBaseBitmap tsrc(gw, gh, 32), tdst(gw, gh, 32);
		WritePatch(&tsrc, tTVPRect(0, 0, gw, gh), srctf);
		WritePatch(&tdst, tTVPRect(0, 0, gw, gh), Pend.before);
		tdst.Blt(0, 0, &tsrc, tTVPRect(0, 0, gw, gh), met, opa, hda);
		std::vector<tjs_uint32> res;
		ReadPatch(&tdst, tTVPRect(0, 0, gw, gh), res);
		if (res != Pend.before)
		{
			static bool told = false;
			if (Log() && !told) { fprintf(stderr, "(3DVN) hires text: blend of a non-transparent text background, left scaled\n"); told = true; }
			return;
		}
	}
	Pend.items.clear();
	for (const Run *r : sel)
		for (Item it : r->items)
		{
			it.x += ox; it.y += oy;
			it.rect.add_offsets(ox, oy);
			if (!it.blend) it.opa = it.opa * opa / 255;
			Pend.items.push_back(it);
		}
	// the runs become one: each event once, in the order it happened (a tint over two neighbouring
	// characters is in both runs' items: replayed twice it multiplied the colour in twice)
	std::stable_sort(Pend.items.begin(), Pend.items.end(), [](const Item &a, const Item &b) { return a.seq < b.seq; });
	Pend.items.erase(std::unique(Pend.items.begin(), Pend.items.end(),
		[](const Item &a, const Item &b) { return a.seq && a.seq == b.seq; }), Pend.items.end());
	Pend.layer = dest;
	Pend.box = dbox;
	Pend.active = true;
}

void tTVP3dvnHires::AfterBlt(tTJSNI_BaseLayer *dest)
{
	if (!Pend.active || Pend.layer != dest) { Pend.active = false; return; }
	Pend.active = false;
	Run run;
	run.box = Pend.box;
	run.before.swap(Pend.before);
	ReadPatch(dest->MainImage, run.box, run.after);
	if (run.after == run.before) return;
	run.premul = dest->DrawFace == dfAddAlpha;
	run.items.swap(Pend.items);
	Layers[dest].runs.push_back(std::move(run));
}

void tTVP3dvnHires::CopiedFromTextLayer(const tTVPBaseBitmap *src)
{
	static bool told = false;
	if (told || !Log() || !src) return;
	for (auto &e : Layers)
		if (e.first->MainImage == src)
		{
			fprintf(stderr, "(3DVN) hires text: copyRect from a layer with text (not followed), left scaled\n");
			told = true;
			return;
		}
}

void tTVP3dvnHires::LayerGone(tTJSNI_BaseLayer *l)
{
	Layers.erase(l);
	if (Pend.layer == l) Pend.active = false, Pend.layer = nullptr;
}

//---------------------------------------------------------------------------
// presenting
//---------------------------------------------------------------------------
namespace {

struct Shown
{
	tTJSNI_BaseLayer *layer;
	tjs_uint order;
	tjs_int ax, ay;     // image (0,0) on the screen (primary coordinates)
	tTVPRect clip;      // visible part, primary coordinates
	tjs_int opacity;    // 0..255, the layer chain's
};

tTVPRect PrevU(0, 0, 0, 0);        // where G was put into the texture last time
SDL_Texture *Overlay = nullptr;
tjs_int OvW = 0, OvH = 0;
std::vector<tjs_uint32> OvBuf;      // premultiplied ARGB
tTVPRect PrevOv(0, 0, 0, 0);       // overlay area drawn last time (screen pixels)
tTVPBaseBitmap *G = nullptr;

bool TypeOk(tTVPLayerType t) { return t == ltOpaque || t == ltAlpha || t == ltAddAlpha; }

class tGDrawable : public tTVPDrawable
{
	tTVPBaseBitmap *Bitmap;
public:
	tGDrawable(tTVPBaseBitmap *b) : Bitmap(b) {}
	tTVPBaseBitmap * GetDrawTargetBitmap(const tTVPRect &rect, tTVPRect &cliprect)
		{ cliprect = rect; return Bitmap; }
	tTVPLayerType GetTargetLayerType() { return ltOpaque; }
	void DrawCompleted(const tTVPRect &destrect, tTVPBaseBitmap *bmp, const tTVPRect &cliprect,
		tTVPLayerType type, tjs_int opacity)
	{
		if (bmp != Bitmap) Bitmap->CopyRect(destrect.left, destrect.top, bmp, cliprect);
	}
};

// debug: KRKR_HIRES_DUMP=DIR checks every frame that the text-free picture (G) differs from the
// game's only where text was drawn, and on failure logs the runs and writes PPMs there
void DumpPPM(const char *name, const tjs_uint32 *px, tjs_int w, tjs_int h, tjs_int stride /* pixels */)
{
	const char *dir = getenv("KRKR_HIRES_DUMP");
	if (!dir || w <= 0 || h <= 0) return;
	static int seq = 0;
	char path[512];
	snprintf(path, sizeof path, "%s/%03d_%s.ppm", dir, seq++, name);
	FILE *f = fopen(path, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", (int)w, (int)h);
	for (tjs_int y = 0; y < h; y++)
		for (tjs_int x = 0; x < w; x++)
		{
			tjs_uint32 c = px[(size_t)y * stride + x];
			unsigned char b[3] = { (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c };
			fwrite(b, 1, 3, f);
		}
	fclose(f);
}

// A string of several characters (G-Senjou's history draws whole lines) drawn at the screen's
// scale one character at a time, each where the game's font put it (times the scale): the
// screen-size font's advances add up differently (the game-size ones are whole pixels each), so
// the line drifted away from the game's text, and the mask (which follows the game's text) cut
// pieces out of its letters
void DrawSpaced(tTVPBaseBitmap &hb, const Item &it, double s, tjs_int cx0, tjs_int cy0, tjs_int cw, tjs_int ch)
{
	static tTVPBaseBitmap *measure = nullptr;   // the game's font, for the advances
	if (!measure) measure = new tTVPBaseBitmap(8, 8, 32);
	measure->SetFont(it.font);
	tTVPFont f = it.font;
	f.Height = (tjs_int)std::lround(f.Height * s);
	hb.SetFont(f);
	tjs_int adv = 0;
	for (const tjs_char *p = it.text.c_str(); *p; p++)
	{
		ttstr one(p, 1);
		hb.DrawText(tTVPRect(0, 0, cw, ch),
			(tjs_int)std::lround((it.x + adv) * s) - cx0, (tjs_int)std::lround(it.y * s) - cy0, one,
			it.color, it.tmet, it.opa, false, it.aa, it.shlevel, it.shcolor,
			(tjs_int)std::lround(it.shwidth * s), (tjs_int)std::lround(it.shofsx * s),
			(tjs_int)std::lround(it.shofsy * s), nullptr);
		adv += measure->GetTextWidth(one);
	}
}

void RenderRun(Run &r, double s)
{
	if (r.cscale == s && !r.cpix.empty()) return;
	r.cscale = s;
	r.cx0 = (tjs_int)std::ceil(r.box.left * s);
	r.cy0 = (tjs_int)std::ceil(r.box.top * s);
	r.cw = (tjs_int)std::ceil(r.box.right * s) - r.cx0;
	r.ch = (tjs_int)std::ceil(r.box.bottom * s) - r.cy0;
	if (r.cw <= 0 || r.ch <= 0) { r.cpix.clear(); return; }
	tTVPBaseBitmap hb(r.cw, r.ch, 32);
	hb.Fill(tTVPRect(0, 0, r.cw, r.ch), 0);
	for (const Item &it : r.items)
	{
		if (it.blend)
		{
			// the source stretched to the screen's scale (nearest), blended the same way
			tjs_int X0 = (tjs_int)std::ceil(it.rect.left * s) - r.cx0, Y0 = (tjs_int)std::ceil(it.rect.top * s) - r.cy0;
			tjs_int X1 = (tjs_int)std::ceil(it.rect.right * s) - r.cx0, Y1 = (tjs_int)std::ceil(it.rect.bottom * s) - r.cy0;
			tjs_int x0 = std::max<tjs_int>(X0, 0), y0 = std::max<tjs_int>(Y0, 0);
			tjs_int x1 = std::min(X1, r.cw), y1 = std::min(Y1, r.ch);
			if (x0 >= x1 || y0 >= y1) continue;
			tjs_int sw = it.rect.get_width(), sh = it.rect.get_height();
			tTVPBaseBitmap sb(x1 - x0, y1 - y0, 32);
			for (tjs_int Y = y0; Y < y1; Y++)
			{
				tjs_uint32 *line = (tjs_uint32 *)sb.GetScanLineForWrite(Y - y0);
				tjs_int sy = std::min(sh - 1, (tjs_int)((Y + r.cy0) / s) - it.rect.top);
				if (sy < 0) sy = 0;
				for (tjs_int X = x0; X < x1; X++)
				{
					tjs_int sx = std::min(sw - 1, (tjs_int)((X + r.cx0) / s) - it.rect.left);
					if (sx < 0) sx = 0;
					line[X - x0] = it.src[(size_t)sy * sw + sx];
				}
			}
			hb.Blt(x0, y0, &sb, tTVPRect(0, 0, x1 - x0, y1 - y0), it.met, it.opa, it.hda);
			continue;
		}
		if (it.text.GetLen() > 1) { DrawSpaced(hb, it, s, r.cx0, r.cy0, r.cw, r.ch); continue; }
		tTVPFont f = it.font;
		f.Height = (tjs_int)std::lround(f.Height * s);
		hb.SetFont(f);
		hb.DrawText(tTVPRect(0, 0, r.cw, r.ch),
			(tjs_int)std::lround(it.x * s) - r.cx0, (tjs_int)std::lround(it.y * s) - r.cy0, it.text,
			it.color, it.tmet, it.opa, false, it.aa, it.shlevel, it.shcolor,
			(tjs_int)std::lround(it.shwidth * s), (tjs_int)std::lround(it.shofsx * s),
			(tjs_int)std::lround(it.shofsy * s), nullptr);
	}
	ReadPatch(&hb, tTVPRect(0, 0, r.cw, r.ch), r.cpix);
}

} // namespace

// Called from the window's present (src/core/sdl2/SDLApplication.cpp) after the game's picture
// was uploaded into "tex" (from "surf"). Returns true when the overlay is to be drawn (then the
// caller redraws the whole window: the picture, then TVP3dvnHiresDrawOverlay). "full" is set
// when the caller must redraw the whole window although the overlay is off (it just went off).
bool TVP3dvnHiresPresent(SDL_Renderer *ren, SDL_Texture *tex, SDL_Surface *surf, bool *full)
{
	return tTVP3dvnHires::Impl::Present(ren, tex, surf, full);
}

bool tTVP3dvnHires::Impl::AnyTransition(tTJSNI_BaseLayer *l)
{
	if (l->InTransition) return true;
	tjs_uint n = l->GetCount();
	for (tjs_uint i = 0; i < n; i++)
		if (AnyTransition(l->GetChildren(i))) return true;
	return false;
}

// The part of "area" (primary coordinates) under visible layers drawn after the one at "order"
// (menus, dialogs, a fading screen, the layer's own children), united into "r"
void tTVP3dvnHires::Impl::Above(tTJSNI_BaseLayer *l, tjs_uint order, const tTVPRect &area, tTVPRect &r)
{
	if (!l->Visible) return;
	if (l->GetOverallOrderIndex() > order)
	{
		tjs_int x = 0, y = 0;
		l->ToPrimaryCoordinates(x, y);
		tTVPRect lr(x, y, x + l->Rect.get_width(), y + l->Rect.get_height()), o;
		if (TVPIntersectRect(&o, lr, area)) Unite(r, o);
	}
	tjs_uint n = l->GetCount();
	for (tjs_uint i = 0; i < n; i++) Above(l->GetChildren(i), order, area, r);
}

// the colour a text layer's text box is filled with to see where it shows through (W)
static tjs_uint32 MarkColour(size_t i)
{
	return 0xff000000 | (tjs_uint32)((0x11 + i * 0x35) & 0xff) << 16 | (tjs_uint32)((0xd3 - i * 0x1d) & 0xff) << 8
		| (tjs_uint32)((0x6b + i * 0x47) & 0xff);
}

static bool Near(tjs_uint32 a, tjs_uint32 b)
{
	for (int sh = 0; sh < 24; sh += 8)
		if (std::abs((int)((a >> sh) & 0xff) - (int)((b >> sh) & 0xff)) > 3) return false;
	return true;
}

bool tTVP3dvnHires::Impl::Present(SDL_Renderer *ren, SDL_Texture *tex, SDL_Surface *surf, bool *full)
{
	*full = false;
	bool active = false;
	tTVPRect U(0, 0, 0, 0);
	std::vector<Shown> shown;
	double s = 0;
	tjs_int lw = 0, lh = 0, ow = 0, oh = 0;
	tTJSNI_BaseLayer *primary = nullptr;

	if (Enabled() && ren && tex && surf && !Layers.empty())
	{
		SDL_RenderGetLogicalSize(ren, &lw, &lh);
		if (lw > 0 && lh > 0 && SDL_GetRendererOutputSize(ren, &ow, &oh) == 0 && lw == surf->w && lh == surf->h)
		{
			s = std::min((double)ow / lw, (double)oh / lh);
			if (SDL_RenderGetIntegerScale(ren)) s = std::floor(s);
		}
	}
	if (s >= 1.2)
	{
		static std::string lastWhy;
		std::string why;
		auto note = [&](tTJSNI_BaseLayer *l, const char *what) {
			char b[160];
			snprintf(b, sizeof b, " [%s %p %u runs: %s]", l->GetName().AsNarrowStdString().c_str(), (void *)l,
				(unsigned)Layers[l].runs.size(), what);
			why += b;
		};
		for (auto it = Layers.begin(); it != Layers.end(); )
		{
			tTJSNI_BaseLayer *l = it->first;
			if (!Verify(l, it->second)) { it = Layers.erase(it); continue; }
			++it;
			if (!l->Manager) { note(l, "no manager"); continue; }
			tTJSNI_BaseLayer *p = l->Manager->GetPrimaryLayer();
			if (!p || p->Rect.get_width() != lw || p->Rect.get_height() != lh) { note(l, "other window"); continue; }
			// the chain up to the primary layer: visible, plain types, not cached
			bool ok = true;
			tjs_int opa = 255;
			tTVPRect clip(0, 0, lw, lh);
			for (tTJSNI_BaseLayer *c = l; c; c = c->Parent)
			{
				if (!c->Visible) { ok = false; note(l, c == l ? "hidden" : "parent hidden"); break; }
				if (c->GetCacheEnabled()) { ok = false; note(l, "cached"); break; }
				if (c == p) break;
				if (!TypeOk(c->DisplayType)) { ok = false; note(l, "layer type"); break; }
				opa = opa * c->Opacity / 255;
				tjs_int cx = 0, cy = 0;
				c->ToPrimaryCoordinates(cx, cy);
				tTVPRect cr(cx, cy, cx + c->Rect.get_width(), cy + c->Rect.get_height());
				if (!TVPIntersectRect(&clip, clip, cr)) { ok = false; note(l, "clipped away"); break; }
				if (!c->Parent) { ok = false; note(l, "not in the tree"); }
			}
			if (!ok) continue;
			if (opa <= 0) { note(l, "transparent"); continue; }
			primary = p;
			Shown sh;
			sh.layer = l;
			sh.order = l->GetOverallOrderIndex();
			sh.ax = l->ImageLeft; sh.ay = l->ImageTop;
			l->ToPrimaryCoordinates(sh.ax, sh.ay);
			sh.clip = clip;
			sh.opacity = opa;
			tTVPRect ub = Layers[l].ubox;
			ub.add_offsets(sh.ax, sh.ay);
			if (!TVPIntersectRect(&ub, ub, clip)) { note(l, "text outside"); continue; }
			Unite(U, ub);
			shown.push_back(sh);
			note(l, "shown");
		}
		if (!shown.empty() && primary && !AnyTransition(primary)) active = true;
		else if (!shown.empty()) why += " [transition]";
		if (getenv("KRKR_HIRES_DEBUG") && why != lastWhy)
		{
			fprintf(stderr, "(3DVN) hires text layers:%s\n", why.c_str());
			lastWhy = why;
		}
	}

	static bool wasActive = false;
	static size_t lastRuns = (size_t)-1, lastShown = (size_t)-1;
	if (Log() && (active != wasActive || (active && (TotalRuns() != lastRuns || shown.size() != lastShown))))
	{
		fprintf(stderr, "(3DVN) hires text: %s, %u runs in %u layers shown, scale %.2f\n",
			active ? "on" : "off", (unsigned)TotalRuns(), (unsigned)shown.size(), s);
		lastRuns = TotalRuns(); lastShown = shown.size();
	}

	// the texture holds G in PrevU from last time: back to the game's picture there
	if (!PrevU.is_empty())
	{
		SDL_Rect r = { PrevU.left, PrevU.top, PrevU.get_width(), PrevU.get_height() };
		SDL_UpdateTexture(tex, &r, (const Uint8 *)surf->pixels + PrevU.top * surf->pitch + PrevU.left * 4, surf->pitch);
		PrevU = tTVPRect(0, 0, 0, 0);
	}
	if (!active)
	{
		*full = wasActive;
		wasActive = false;
		return false;
	}
	wasActive = true;

	// 1. G: the screen in U composed with the text-free layers
	if (!G || (tjs_int)G->GetWidth() != lw || (tjs_int)G->GetHeight() != lh)
	{
		delete G;
		G = new tTVPBaseBitmap(lw, lh, 32);
	}
	std::vector<std::vector<tjs_uint32>> saved(shown.size());
	for (size_t i = 0; i < shown.size(); i++)
	{
		LayerRuns &lr = Layers[shown[i].layer];
		ReadPatch(shown[i].layer->MainImage, lr.ubox, saved[i]);
		WritePatch(shown[i].layer->MainImage, lr.ubox, lr.textfree);
	}
	try
	{
		tGDrawable d(G);
		tTVPComplexRect region;
		region.Or(U);
		primary->InternalComplete2(region, &d);
	}
	catch (...)
	{
		for (size_t i = 0; i < shown.size(); i++)
			WritePatch(shown[i].layer->MainImage, Layers[shown[i].layer].ubox, saved[i]);
		throw;
	}
	for (size_t i = 0; i < shown.size(); i++)
		WritePatch(shown[i].layer->MainImage, Layers[shown[i].layer].ubox, saved[i]);

	// 1b. W: where layers above a text layer overlap its text (R), the screen composed again with
	// each text layer's text box filled with its own colour: where that colour comes out unchanged
	// the text is uncovered; elsewhere in R a menu, dialog or fading screen is over it (maybe
	// translucent: F still differs from G there) and the game's own pixels are shown, no overlay.
	// wl[i] is the layer of colour i; wid: per pixel of U the uncovered layer's index, 0xff for
	// "outside R" (nothing above), 0xfe for covered.
	std::vector<tTJSNI_BaseLayer *> wl;
	tTVPRect R(0, 0, 0, 0);
	for (size_t i = 0; i < shown.size(); i++)
	{
		wl.push_back(shown[i].layer);
		tTVPRect ub = Layers[shown[i].layer].ubox;
		ub.add_offsets(shown[i].ax, shown[i].ay);
		if (TVPIntersectRect(&ub, ub, shown[i].clip) && TVPIntersectRect(&ub, ub, U))
			Above(primary, shown[i].order, ub, R);
	}
	std::vector<unsigned char> wid((size_t)U.get_width() * U.get_height(), 0xff);
	if (!R.is_empty() && wl.size() < 0xfe)
	{
		static tTVPBaseBitmap *W = nullptr;
		if (!W || (tjs_int)W->GetWidth() != lw || (tjs_int)W->GetHeight() != lh)
		{
			delete W;
			W = new tTVPBaseBitmap(lw, lh, 32);
		}
		for (size_t i = 0; i < shown.size(); i++)
		{
			LayerRuns &lr = Layers[shown[i].layer];
			std::vector<tjs_uint32> fill(lr.textfree.size(), MarkColour(i));
			WritePatch(shown[i].layer->MainImage, lr.ubox, fill);
		}
		try
		{
			tGDrawable d(W);
			tTVPComplexRect region;
			region.Or(R);
			primary->InternalComplete2(region, &d);
		}
		catch (...)
		{
			for (size_t i = 0; i < shown.size(); i++)
				WritePatch(shown[i].layer->MainImage, Layers[shown[i].layer].ubox, saved[i]);
			throw;
		}
		for (size_t i = 0; i < shown.size(); i++)
			WritePatch(shown[i].layer->MainImage, Layers[shown[i].layer].ubox, saved[i]);
		tjs_int uw0 = U.get_width();
		for (tjs_int y = R.top; y < R.bottom; y++)
		{
			const tjs_uint32 *w = (const tjs_uint32 *)W->GetScanLine(y);
			for (tjs_int x = R.left; x < R.right; x++)
			{
				unsigned char k = 0xfe;
				for (size_t i = 0; i < wl.size(); i++)
					if (Near(w[x], MarkColour(i))) { k = (unsigned char)i; break; }
				wid[(size_t)(y - U.top) * uw0 + (x - U.left)] = k;
			}
		}
	}
	if (getenv("KRKR_HIRES_DEBUG"))
	{
		static std::string last;
		size_t cov = 0;
		for (unsigned char k : wid) cov += k == 0xfe;
		char b[160];
		snprintf(b, sizeof b, "(3DVN) hires text: above the text %d,%d-%d,%d, covered %u px\n",
			(int)R.left, (int)R.top, (int)R.right, (int)R.bottom, (unsigned)cov);
		if (last != b) { fputs(b, stderr); last = b; }
	}

	// debug: G may differ from the frame only where a run changed pixels (dilated by 2)
	if (getenv("KRKR_HIRES_DUMP"))
	{
		tjs_int uw0 = U.get_width(), uh0 = U.get_height();
		std::vector<unsigned char> txt((size_t)uw0 * uh0, 0);
		for (const Shown &sh : shown)
			for (const Run &r : Layers[sh.layer].runs)
			{
				tjs_int bw = r.box.get_width();
				for (tjs_int y = r.box.top; y < r.box.bottom; y++)
					for (tjs_int x = r.box.left; x < r.box.right; x++)
					{
						size_t k = (size_t)(y - r.box.top) * bw + (x - r.box.left);
						if (r.before[k] == r.after[k]) continue;
						for (tjs_int yy = y - 2; yy <= y + 2; yy++)
							for (tjs_int xx = x - 2; xx <= x + 2; xx++)
							{
								tjs_int sx = sh.ax + xx - U.left, sy = sh.ay + yy - U.top;
								if (sx >= 0 && sy >= 0 && sx < uw0 && sy < uh0) txt[(size_t)sy * uw0 + sx] = 1;
							}
					}
			}
		size_t bad = 0;
		std::vector<tjs_uint32> badpx((size_t)uw0 * uh0, 0);
		for (tjs_int y = 0; y < uh0; y++)
		{
			const tjs_uint32 *f = (const tjs_uint32 *)((const Uint8 *)surf->pixels + (U.top + y) * surf->pitch) + U.left;
			const tjs_uint32 *g = (const tjs_uint32 *)G->GetScanLine(U.top + y) + U.left;
			for (tjs_int x = 0; x < uw0; x++)
			{
				size_t k = (size_t)y * uw0 + x;
				if (((f[x] ^ g[x]) & 0xffffff) && !txt[k]) { bad++; badpx[k] = 0xff0000; }
				else if (txt[k]) badpx[k] = 0x404040;
			}
		}
		static int badSets = 0;
		if (bad * 100 > (size_t)uw0 * uh0 && badSets < 4)
		{
			badSets++;
			fprintf(stderr, "(3DVN) hires BAD: G differs outside the text in %u of %u pixels; U %d,%d-%d,%d\n",
				(unsigned)bad, (unsigned)(uw0 * uh0), (int)U.left, (int)U.top, (int)U.right, (int)U.bottom);
			for (size_t i = 0; i < shown.size(); i++)
			{
				const LayerRuns &lr = Layers[shown[i].layer];
				fprintf(stderr, "(3DVN) hires BAD:  layer %u %p at %d,%d type %d ubox %d,%d-%d,%d, %u runs\n", (unsigned)i,
					(void *)shown[i].layer, (int)shown[i].ax, (int)shown[i].ay, (int)shown[i].layer->DisplayType,
					(int)lr.ubox.left, (int)lr.ubox.top, (int)lr.ubox.right, (int)lr.ubox.bottom, (unsigned)lr.runs.size());
				for (const Run &r : lr.runs)
				{
					unsigned nb = 0;
					for (const Item &it : r.items) nb += it.blend;
					fprintf(stderr, "(3DVN) hires BAD:    run box %d,%d-%d,%d items %u (blends %u)\n", (int)r.box.left,
						(int)r.box.top, (int)r.box.right, (int)r.box.bottom, (unsigned)r.items.size(), nb);
				}
			}
			DumpPPM("BADF", (const tjs_uint32 *)((const Uint8 *)surf->pixels + U.top * surf->pitch) + U.left, uw0, uh0, surf->pitch / 4);
			{
				std::vector<tjs_uint32> g((size_t)uw0 * uh0);   // bottom-up bitmap: row by row
				for (tjs_int y = 0; y < uh0; y++)
					memcpy(&g[(size_t)y * uw0], (const tjs_uint32 *)G->GetScanLine(U.top + y) + U.left, uw0 * 4);
				DumpPPM("BADG", g.data(), uw0, uh0, uw0);
			}
			DumpPPM("BADmap", badpx.data(), uw0, uh0, uw0);
			for (size_t i = 0; i < shown.size(); i++)
			{
				const LayerRuns &lr = Layers[shown[i].layer];
				std::vector<tjs_uint32> a1(saved[i].size()), a2(saved[i].size());
				for (size_t k = 0; k < a1.size(); k++) { a1[k] = (saved[i][k] >> 24) * 0x010101; a2[k] = (lr.textfree[k] >> 24) * 0x010101; }
				char n[32];
				snprintf(n, sizeof n, "BADL%u_A", (unsigned)i);
				DumpPPM(n, a1.data(), lr.ubox.get_width(), lr.ubox.get_height(), lr.ubox.get_width());
				snprintf(n, sizeof n, "BADL%u_tfA", (unsigned)i);
				DumpPPM(n, a2.data(), lr.ubox.get_width(), lr.ubox.get_height(), lr.ubox.get_width());
			}
		}
	}

	// 2. where the text shows: F and G differ (widened by a pixel)
	tjs_int uw = U.get_width(), uh = U.get_height();
	std::vector<unsigned char> diff((size_t)uw * uh), mask((size_t)uw * uh, 0);
	for (tjs_int y = 0; y < uh; y++)
	{
		const tjs_uint32 *f = (const tjs_uint32 *)((const Uint8 *)surf->pixels + (U.top + y) * surf->pitch) + U.left;
		const tjs_uint32 *g = (const tjs_uint32 *)G->GetScanLine(U.top + y) + U.left;
		for (tjs_int x = 0; x < uw; x++) diff[(size_t)y * uw + x] = ((f[x] ^ g[x]) & 0xffffff) != 0;
	}
	for (tjs_int y = 0; y < uh; y++)
		for (tjs_int x = 0; x < uw; x++)
			if (diff[(size_t)y * uw + x])
				for (tjs_int yy = std::max<tjs_int>(0, y - 1); yy <= std::min(uh - 1, y + 1); yy++)
					for (tjs_int xx = std::max<tjs_int>(0, x - 1); xx <= std::min(uw - 1, x + 1); xx++)
						mask[(size_t)yy * uw + xx] = 1;

	// 3. the texture shows G in U
	{
		// krkr bitmaps are bottom-up: GetScanLine(y + 1) is *before* GetScanLine(y) in memory, so the
		// rows are gathered top-down (uploading from GetScanLine(U.top) with the pitch sent the rows
		// above U, never composed this frame: stale pictures in the text box)
		std::vector<tjs_uint32> rows((size_t)uw * uh);
		for (tjs_int y = 0; y < uh; y++)
			memcpy(&rows[(size_t)y * uw], (const tjs_uint32 *)G->GetScanLine(U.top + y) + U.left, uw * 4);
		if (!R.is_empty())   // covered text: the game's pixels
			for (tjs_int y = R.top - U.top; y < R.bottom - U.top; y++)
			{
				const tjs_uint32 *f = (const tjs_uint32 *)((const Uint8 *)surf->pixels + (U.top + y) * surf->pitch) + U.left;
				for (tjs_int x = R.left - U.left; x < R.right - U.left; x++)
					if (wid[(size_t)y * uw + x] == 0xfe) rows[(size_t)y * uw + x] = f[x];
			}
		SDL_Rect r = { U.left, U.top, uw, uh };
		SDL_UpdateTexture(tex, &r, rows.data(), uw * 4);
		PrevU = U;
	}

	// 4. the text at the screen's resolution
	tjs_int pw = (tjs_int)std::lround(lw * s), ph = (tjs_int)std::lround(lh * s);
	if (!Overlay || OvW != pw || OvH != ph)
	{
		if (Overlay) SDL_DestroyTexture(Overlay);
		Overlay = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, pw, ph);
		if (!Overlay) { wasActive = false; *full = true; return false; }
		SDL_BlendMode pm = SDL_ComposeCustomBlendMode(
			SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
			SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
		int err = SDL_SetTextureBlendMode(Overlay, pm);
		SDL_SetTextureScaleMode(Overlay, SDL_ScaleModeNearest);
		if (Log()) fprintf(stderr, "(3DVN) hires text: overlay %dx%d (premultiplied blend %s)\n",
			pw, ph, err == 0 ? "ok" : SDL_GetError());
		OvW = pw; OvH = ph;
		OvBuf.assign((size_t)pw * ph, 0);
		PrevOv = tTVPRect(0, 0, pw, ph);
	}
	for (tjs_int y = PrevOv.top; y < PrevOv.bottom; y++)
		memset(&OvBuf[(size_t)y * pw + PrevOv.left], 0, PrevOv.get_width() * 4);
	tTVPRect cur(0, 0, 0, 0);
	std::sort(shown.begin(), shown.end(), [](const Shown &a, const Shown &b) { return a.order < b.order; });
	for (const Shown &sh : shown)
	{
		unsigned char me = (unsigned char)(std::find(wl.begin(), wl.end(), sh.layer) - wl.begin());
		for (Run &r : Layers[sh.layer].runs)
		{
			tTVPRect ar = r.box;
			ar.add_offsets(sh.ax, sh.ay);
			if (!TVPIntersectRect(&ar, ar, sh.clip) || !TVPIntersectRect(&ar, ar, U)) continue;
			RenderRun(r, s);
			if (r.cpix.empty()) continue;
			// screen pixels X with floor(X / s) inside ar
			tjs_int X0 = (tjs_int)std::ceil(ar.left * s), X1 = std::min(pw, (tjs_int)std::ceil(ar.right * s));
			tjs_int Y0 = (tjs_int)std::ceil(ar.top * s), Y1 = std::min(ph, (tjs_int)std::ceil(ar.bottom * s));
			tjs_int bx = (tjs_int)std::lround(sh.ax * s) + r.cx0, by = (tjs_int)std::lround(sh.ay * s) + r.cy0;
			X0 = std::max(X0, bx); Y0 = std::max(Y0, by);
			X1 = std::min(X1, bx + r.cw); Y1 = std::min(Y1, by + r.ch);
			if (X0 >= X1 || Y0 >= Y1) continue;
			Unite(cur, tTVPRect(X0, Y0, X1, Y1));
			for (tjs_int Y = Y0; Y < Y1; Y++)
			{
				tjs_int ly = (tjs_int)(Y / s) - U.top;
				if (ly < 0 || ly >= uh) continue;
				const tjs_uint32 *src = &r.cpix[(size_t)(Y - by) * r.cw];
				tjs_uint32 *dst = &OvBuf[(size_t)Y * pw];
				for (tjs_int X = X0; X < X1; X++)
				{
					tjs_int lx = (tjs_int)(X / s) - U.left;
					if (lx < 0 || lx >= uw || !mask[(size_t)ly * uw + lx]) continue;
					unsigned char wk = wid[(size_t)ly * uw + lx];
					if (wk != 0xff && wk != me) continue;   // covered (1b)
					tjs_uint32 c = src[X - bx];
					tjs_uint32 a = (c >> 24) * sh.opacity / 255;
					if (!a) continue;
					// straight alpha: colour times alpha; premultiplied: colour times the layer's opacity
					tjs_uint32 k = r.premul ? (tjs_uint32)sh.opacity : a;
					tjs_uint32 d = dst[X], na = 255 - a;
					tjs_uint32 rr = std::min<tjs_uint32>(255, (((c >> 16) & 0xff) * k + ((d >> 16) & 0xff) * na) / 255);
					tjs_uint32 gg = std::min<tjs_uint32>(255, (((c >> 8) & 0xff) * k + ((d >> 8) & 0xff) * na) / 255);
					tjs_uint32 bb = std::min<tjs_uint32>(255, ((c & 0xff) * k + (d & 0xff) * na) / 255);
					tjs_uint32 aa = a + ((d >> 24) * na) / 255;
					dst[X] = (aa << 24) | (rr << 16) | (gg << 8) | bb;
				}
			}
		}
	}
	tTVPRect up = cur;
	if (!PrevOv.is_empty()) Unite(up, PrevOv);
	if (!up.is_empty())
	{
		SDL_Rect r = { up.left, up.top, up.get_width(), up.get_height() };
		SDL_UpdateTexture(Overlay, &r, &OvBuf[(size_t)up.top * pw + up.left], pw * 4);
	}
	PrevOv = cur;
	return true;
}

void TVP3dvnHiresDrawOverlay(SDL_Renderer *ren)
{
	const char *noov = getenv("KRKR_HIRES_NOOV");   // debug: the text-free picture alone
	if (Overlay && !(noov && *noov)) SDL_RenderCopy(ren, Overlay, nullptr, nullptr);
}
