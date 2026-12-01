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
#include "Profile3dvn.h"
#include <SDL.h>
#include <vector>
#include <map>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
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
tjs_uint64 RunSerial = 0;

struct Run
{
	tjs_uint64 serial = ++RunSerial;    // new for every change of the run (to see that nothing changed)
	tTVPRect box;                       // pixels it changed (image coordinates)
	std::vector<tjs_uint32> before, after;
	std::vector<Item> items;
	bool premul = false;                // the layer's pixels are premultiplied (add-alpha face)
	tTVPRect limit = tTVPRect(0, 0, 0, 0);   // (when not empty) shown only in there: text blended in from
	                                    // another layer stays inside the rectangle it came in (see RunPad)
	// drawn at the screen's scale (in the layer's pixel format), image coordinates times scale
	double cscale = 0;
	tjs_int cx0 = 0, cy0 = 0, cw = 0, ch = 0;
	std::vector<tjs_uint32> cpix;
	size_t cdone = 0;                   // items drawn into cpix (a blend appended later is drawn over it)
};

struct LayerRuns
{
	std::vector<Run> runs;
	// from the last verification: the layer's pixels in ubox with all valid runs taken out
	tTVPRect ubox;
	std::vector<tjs_uint32> textfree;
	// the layer's pixels in ubox and the runs' serials then (when both are the same, so is the result)
	std::vector<tjs_uint32> raw;
	std::vector<tjs_uint64> rawSer;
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
	tTVPRect limit;            // blends: the destination rectangle of the blend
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
	if (u == lr.ubox && lr.rawSer.size() == lr.runs.size() && lr.raw.size() == (size_t)u.get_width() * u.get_height())
	{
		bool same = true;
		for (size_t i = 0; i < lr.runs.size() && same; i++) same = lr.runs[i].serial == lr.rawSer[i];
		tjs_int w = u.get_width();
		for (tjs_int y = u.top; y < u.bottom && same; y++)
			same = !memcmp(&lr.raw[(size_t)(y - u.top) * w], (const tjs_uint32 *)img->GetScanLine(y) + u.left, w * 4);
		if (same) return true;
	}
	lr.ubox = u;
	ReadPatch(img, u, lr.textfree);
	lr.raw = lr.textfree;
	static std::vector<bool> ok;
	ok.assign(lr.runs.size(), false);
	for (size_t i = lr.runs.size(); i-- > 0; )
	{
		Run &r = lr.runs[i];
		ok[i] = SubEquals(lr.textfree, u, r.box, r.after);
		if (ok[i]) SubWrite(lr.textfree, u, r.box, r.before);
		else if (getenv("KRKR_HIRES_DEBUG"))
		{
			size_t n = 0; tjs_int fx = -1, fy = -1; tjs_uint32 fa = 0, fn = 0;
			tjs_int bw = r.box.get_width(), uw = u.get_width();
			for (tjs_int y = r.box.top; y < r.box.bottom; y++)
				for (tjs_int x = r.box.left; x < r.box.right; x++)
				{
					tjs_uint32 a = r.after[(size_t)(y - r.box.top) * bw + x - r.box.left];
					tjs_uint32 c = lr.textfree[(size_t)(y - u.top) * uw + x - u.left];
					if (a != c && c) { if (!n) fx = x, fy = y, fa = a, fn = c; n++; }
				}
			// (not when cleared: then all those pixels are 0)
			if (n) fprintf(stderr, "(3DVN) hires forget: layer %p run %u/%u box %d,%d-%d,%d items %u: %u px differ (not cleared), first %d,%d after %08x now %08x\n",
				(void *)l, (unsigned)i, (unsigned)lr.runs.size(), (int)r.box.left, (int)r.box.top, (int)r.box.right, (int)r.box.bottom,
				(unsigned)r.items.size(), (unsigned)n, (int)fx, (int)fy, (unsigned)fa, (unsigned)fn);
		}
	}
	size_t j = 0;
	for (size_t i = 0; i < lr.runs.size(); i++)
		if (ok[i]) { if (j != i) lr.runs[j] = std::move(lr.runs[i]); j++; }
	lr.runs.resize(j);
	lr.rawSer.clear();
	for (const Run &r : lr.runs) lr.rawSer.push_back(r.serial);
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
	if (w <= 0 || h <= 0) return;
	// (two scratch bitmaps kept and grown: G-Senjou tints every character, this ran for every run
	// a tint touched, each time making two bitmaps; Blt touches only the w x h corner)
	static tTVPBaseBitmap *dp = nullptr, *sp = nullptr;
	if (!dp || (tjs_int)dp->GetWidth() < w || (tjs_int)dp->GetHeight() < h)
	{
		tjs_int nw = std::max<tjs_int>(w, dp ? (tjs_int)dp->GetWidth() : 0), nh = std::max<tjs_int>(h, dp ? (tjs_int)dp->GetHeight() : 0);
		delete dp; delete sp;
		dp = new tTVPBaseBitmap(nw, nh, 32);
		sp = new tTVPBaseBitmap(nw, nh, 32);
	}
	tTVPBaseBitmap &d = *dp, &sb = *sp;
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
		// (cpix kept: RenderRun draws the new item over it)
		r.serial = ++RunSerial;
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
	if (getenv("KRKR_HIRES_DEBUG"))
		fprintf(stderr, "(3DVN) hires blend: %p (face %d type %d) -> %p (face %d type %d) at %d,%d rect %d,%d-%d,%d met %d opa %d hda %d, runs %d,%d-%d,%d\n",
			(void *)sl, (int)sl->DrawFace, (int)sl->DisplayType, (void *)dest, (int)dest->DrawFace, (int)dest->DisplayType, (int)dx, (int)dy, (int)rect.left, (int)rect.top, (int)rect.right, (int)rect.bottom,
			(int)met, (int)opa, (int)hda, (int)gbox.left, (int)gbox.top, (int)gbox.right, (int)gbox.bottom);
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
	// The blend also reaches text the destination already has outside the copied text (KAG's line
	// layer is taller than its text: blended in, it overlaps the bottom of the line above). There
	// the text-free source is blended as a tint (as in Tint): KiriKiri's C blends (ARM) change
	// pixels under a transparent source by a level (TVPAddAlphaBlend_a_a: d * 255 >> 8), which made
	// the line above fail verification when the next line was blended in: that line fell back to
	// the scaled text (the "jitter" of the old lines when the third line starts, on the Shield).
	if (sl != dest)
	{
		auto f = Layers.find(dest);
		if (f != Layers.end() && !f->second.runs.empty())
		{
			tTVPRect R = rect;
			R.add_offsets(ox, oy);
			std::vector<tjs_uint32> sp;   // the text-free source over rect
			tjs_uint seq = 0;
			for (Run &r : f->second.runs)
			{
				tTVPRect o;
				if (!TVPIntersectRect(&o, r.box, R)) continue;
				if (sp.empty())
				{
					ReadPatch(src, rect, sp);
					tjs_int rw = rect.get_width(), gw = gbox.get_width();
					for (tjs_int y = gbox.top; y < gbox.bottom; y++)
						memcpy(&sp[(size_t)(y - rect.top) * rw + (gbox.left - rect.left)], &srctf[(size_t)(y - gbox.top) * gw], gw * 4);
				}
				std::vector<tjs_uint32> b = r.before, a = r.after;
				BltPatch(b, r.box, o, sp, R, met, opa, hda);
				BltPatch(a, r.box, o, sp, R, met, opa, hda);
				if (a == r.after && b == r.before) continue;   // (SSE2: a transparent source changes nothing)
				r.before.swap(b); r.after.swap(a);
				Item it;
				it.blend = true; it.rect = R; it.src = sp; it.met = met; it.opa = opa; it.hda = hda;
				it.x = it.y = 0;
				it.seq = seq ? seq : (seq = ++Seq);
				r.items.push_back(std::move(it));
				// (cpix kept: RenderRun draws the new item over it)
				r.serial = ++RunSerial;
			}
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
	Pend.limit = rect;
	Pend.limit.add_offsets(ox, oy);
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
	run.limit = Pend.limit;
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
std::vector<tjs_uint32> GRows;      // G in U as uploaded last time (top-down rows)

bool TypeOk(tTVPLayerType t) { return t == ltOpaque || t == ltAlpha || t == ltAddAlpha; }

// KRKR_HIRES_PROF=1: every 2 s, the average ms per present of each phase, the time
// between presents and the process's CPU time per present (also with -hirestext=no)
struct Prof
{
	enum { Verify, Compose, Dump, Mask, UploadG, Overlay, UploadOv, Total, N };
	double sum[N] = {}, one[N] = {}, cpu0 = 0, wall0 = 0, start = 0, maxTotal = 0;
	Uint64 t = 0, t0 = 0;
	int frames = 0, active = 0, partial = 0, skipped = 0;
	static bool Own() { static int on = -1; if (on < 0) { const char *e = getenv("KRKR_HIRES_PROF"); on = e && *e ? 1 : 0; } return on == 1; }
	static bool On() { return Own() || TVP3dvnProfOn; }   // also for Profile3dvn.cpp's line
	static double Ms(Uint64 a, Uint64 b) { return (double)(b - a) * 1000.0 / (double)SDL_GetPerformanceFrequency(); }
	static double CpuMs() { timespec ts; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; }
	void Start() { if (On()) t = t0 = SDL_GetPerformanceCounter(); for (double &v : one) v = 0; }
	void Lap(int phase) { if (!On()) return; Uint64 n = SDL_GetPerformanceCounter(); double ms = Ms(t, n); sum[phase] += ms; one[phase] += ms; t = n; TVP3dvnProfHires(phase, ms); }
	void End(bool act)
	{
		if (!Own()) return;
		double total = Ms(t0, SDL_GetPerformanceCounter());
		sum[Total] += total;
		maxTotal = std::max(maxTotal, total);
		// KRKR_HIRES_SLOW=MS: each present over MS ms, its phases
		static double slow = getenv("KRKR_HIRES_SLOW") ? atof(getenv("KRKR_HIRES_SLOW")) : 0;
		if (slow > 0 && total > slow)
			fprintf(stderr, "(3DVN) hires slow: %.2f ms: verify %.2f compose %.2f cover %.2f mask %.2f uploadG %.2f overlay %.2f uploadOv %.2f\n",
				total, one[Verify], one[Compose], one[Dump], one[Mask], one[UploadG], one[Overlay], one[UploadOv]);
		active += act;
		frames++;
		double cpu = CpuMs(), wall = SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency();
		if (wall0 == 0) start = wall;
		else if (wall - wall0 < 2000) return;
		else
			fprintf(stderr, "(3DVN) hires prof: t=%.0fs %d presents (%d on, %d partial, %d unchanged), ms each: verify %.3f compose %.3f dump %.3f mask %.3f uploadG %.3f "
				"overlay %.3f uploadOv %.3f total %.3f (max %.2f) | between presents %.2f, process CPU %.2f\n", (wall - start) / 1000, frames, active, partial, skipped,
				sum[Verify] / frames, sum[Compose] / frames, sum[Dump] / frames, sum[Mask] / frames, sum[UploadG] / frames,
				sum[Overlay] / frames, sum[UploadOv] / frames, sum[Total] / frames, maxTotal, (wall - wall0) / frames, (cpu - cpu0) / frames);
		cpu0 = cpu; wall0 = wall;
		for (double &v : sum) v = 0;
		maxTotal = 0;
		frames = active = partial = skipped = 0;
	}
} Pf;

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

// a picture of rectangle "from" (rows of its width) moved into the layout of rectangle "to" (around it)
template <class T> void Regrid(std::vector<T> &v, const tTVPRect &from, const tTVPRect &to)
{
	tjs_int fw = from.get_width(), tw = to.get_width();
	if (v.size() != (size_t)fw * from.get_height()) { v.assign((size_t)tw * to.get_height(), T()); return; }
	std::vector<T> n((size_t)tw * to.get_height(), T());
	for (tjs_int y = from.top; y < from.bottom; y++)
		memcpy(&n[(size_t)(y - to.top) * tw + (from.left - to.left)], &v[(size_t)(y - from.top) * fw], fw * sizeof(T));
	v.swap(n);
}

// A run's text drawn at the screen's size reaches a little past the pixels it changed at the
// game's size (the bigger font's glyphs and shadows are not exactly k times the small ones: the
// shadow under the letters came out up to 2 screen pixels deeper). Each run is drawn, and shown,
// in its box widened by this many game pixels (the mask still limits it to where text shows):
// clipped to their own boxes, KAG's characters (one run each in the line layer) lost the bottom of
// their shadows, which came back when the line was blended into the message layer as one run
// (the line above jumped when the next one started)
const tjs_int RunPad = 2;
tTVPRect Padded(const tTVPRect &b) { return tTVPRect(b.left - RunPad, b.top - RunPad, b.right + RunPad, b.bottom + RunPad); }
// where a run is drawn: its box widened, but not past its limit (KAG's line layer clips the shadow
// of letters going down to its bottom; blended into the message layer, the run keeps that edge)
tTVPRect Area(const Run &r)
{
	tTVPRect a = Padded(r.box);
	if (!r.limit.is_empty() && !TVPIntersectRect(&a, a, r.limit)) a = r.box;
	return a;
}

void RenderRun(Run &r, double s)
{
	// (a blend appended to a run already drawn at this scale: drawn over its picture, the same
	// steps as drawing all again; on ARM every line blended into the message layer adds one to the
	// line above)
	bool more = r.cscale == s && !r.cpix.empty();
	if (more && r.cdone == r.items.size()) return;
	Uint64 t0 = SDL_GetPerformanceCounter();
	size_t from = more ? r.cdone : 0;
	r.cscale = s;
	r.cdone = r.items.size();
	if (!more)
	{
		const tTVPRect pb = Area(r);
		r.cx0 = (tjs_int)std::ceil(pb.left * s);
		r.cy0 = (tjs_int)std::ceil(pb.top * s);
		r.cw = (tjs_int)std::ceil(pb.right * s) - r.cx0;
		r.ch = (tjs_int)std::ceil(pb.bottom * s) - r.cy0;
	}
	if (r.cw <= 0 || r.ch <= 0) { r.cpix.clear(); return; }
	tTVPBaseBitmap hb(r.cw, r.ch, 32);
	if (more) WritePatch(&hb, tTVPRect(0, 0, r.cw, r.ch), r.cpix);
	else hb.Fill(tTVPRect(0, 0, r.cw, r.ch), 0);
	double tb = 0, tc = 0;
	for (size_t ii = from; ii < r.items.size(); ii++)
	{
		const Item &it = r.items[ii];
		Uint64 ti = SDL_GetPerformanceCounter();
		struct Acc { Uint64 t; double &a; ~Acc() { a += (double)(SDL_GetPerformanceCounter() - t) * 1000.0 / SDL_GetPerformanceFrequency(); } } acc{ti, it.blend ? tb : tc};
		if (it.blend)
		{
			// the source stretched to the screen's scale (nearest), blended the same way
			tjs_int X0 = (tjs_int)std::ceil(it.rect.left * s) - r.cx0, Y0 = (tjs_int)std::ceil(it.rect.top * s) - r.cy0;
			tjs_int X1 = (tjs_int)std::ceil(it.rect.right * s) - r.cx0, Y1 = (tjs_int)std::ceil(it.rect.bottom * s) - r.cy0;
			tjs_int x0 = std::max<tjs_int>(X0, 0), y0 = std::max<tjs_int>(Y0, 0);
			tjs_int x1 = std::min(X1, r.cw), y1 = std::min(Y1, r.ch);
			if (x0 >= x1 || y0 >= y1) continue;
			tjs_int sw = it.rect.get_width(), sh = it.rect.get_height();
			// (one bitmap kept for all blends; a source of one colour, as G-Senjou's speaker tint
			// is, filled; else the source columns of the screen columns worked out once)
			static tTVPBaseBitmap *sbp = nullptr;
			if (!sbp || (tjs_int)sbp->GetWidth() < x1 - x0 || (tjs_int)sbp->GetHeight() < y1 - y0)
			{
				tjs_int nw = std::max<tjs_int>(x1 - x0, sbp ? (tjs_int)sbp->GetWidth() : 0);
				tjs_int nh = std::max<tjs_int>(y1 - y0, sbp ? (tjs_int)sbp->GetHeight() : 0);
				delete sbp;
				sbp = new tTVPBaseBitmap(nw, nh, 32);
			}
			tTVPBaseBitmap &sb = *sbp;
			bool uniform = !it.src.empty() && std::all_of(it.src.begin(), it.src.end(), [&](tjs_uint32 c) { return c == it.src[0]; });
			static std::vector<tjs_int> col;
			if (!uniform)
			{
				col.resize(x1 - x0);
				for (tjs_int X = x0; X < x1; X++)
				{
					tjs_int sx = std::min(sw - 1, (tjs_int)((X + r.cx0) / s) - it.rect.left);
					col[X - x0] = sx < 0 ? 0 : sx;
				}
			}
			for (tjs_int Y = y0; Y < y1; Y++)
			{
				tjs_uint32 *line = (tjs_uint32 *)sb.GetScanLineForWrite(Y - y0);
				if (uniform) { std::fill(line, line + (x1 - x0), it.src[0]); continue; }
				tjs_int sy = std::min(sh - 1, (tjs_int)((Y + r.cy0) / s) - it.rect.top);
				if (sy < 0) sy = 0;
				const tjs_uint32 *srow = &it.src[(size_t)sy * sw];
				for (tjs_int X = 0; X < x1 - x0; X++) line[X] = srow[col[X]];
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
	static const bool tm = getenv("KRKR_HIRES_SLOW") != nullptr;
	if (tm)
	{
		unsigned nb = 0, nc = 0;
		for (const Item &it : r.items) { nb += it.blend; nc += it.blend ? 0 : it.text.GetLen(); }
		fprintf(stderr, "(3DVN) hires render: %.2f ms, %dx%d, %u items from %u (%u blends %.2f ms, %u chars %.2f ms)\n",
			(double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency(), (int)r.cw, (int)r.ch,
			(unsigned)r.items.size(), (unsigned)from, nb, tb, nc, tc);
	}
}

// The overlay on the GPU (at whole multiples, when the renderer has render targets and custom
// blend modes; KRKR_HIRES_CPUOV=1 keeps the CPU overlay): instead of composing every run into a
// screen-size buffer on the CPU and uploading what changed, each run's picture is a texture of
// its own (uploaded once, premultiplied), G is a texture of its own (the window's picture keeps
// the game's, so nothing is put back), and the mask is a texture at the game's size per text
// layer (alpha 255 where that layer's text shows). When anything changed the overlay (a render
// target, screen-size) is drawn again: each layer's runs into a scratch target, multiplied with
// its mask, put over the overlay. Every frame: G, then the overlay over it.
struct RunTex { SDL_Texture *t = nullptr; double s = 0; unsigned used = 0; };
std::map<tjs_uint64, RunTex> RunTexs;    // by run serial (new for every change of a run)
unsigned RebuildNo = 0;
SDL_Texture *GTex = nullptr;              // G, at the game's size (holds it in U)
std::vector<SDL_Texture *> MaskTex;       // per shown text layer (wl's order), the game's size
SDL_Texture *Scratch = nullptr;           // a layer's runs before its mask (screen size)
SDL_Texture *OvT = nullptr;               // the overlay (screen size)
tTVPRect GpuOv(0, 0, 0, 0);               // its part with text (screen pixels)
tjs_int GTexW = 0, GTexH = 0;
tTVPRect GpuU(0, 0, 0, 0);                // where G is drawn (when the GPU overlay is on)
bool GpuOn = false;                       // the last present drew the overlay on the GPU
bool GpuBroken = false;                   // a texture or blend mode failed: CPU overlay from now on
bool TargetsLost = false;                 // SDL_RENDER_TARGETS_RESET / DEVICE_RESET seen
bool DeviceLost = false;

SDL_BlendMode PremulBlend()
{
	return SDL_ComposeCustomBlendMode(
		SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
		SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
}
// the destination times the source's alpha (the mask)
SDL_BlendMode MaskBlend()
{
	return SDL_ComposeCustomBlendMode(
		SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
		SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
}

int SDLCALL GpuEventWatch(void *, SDL_Event *e)
{
	if (e->type == SDL_RENDER_TARGETS_RESET) TargetsLost = true;
	if (e->type == SDL_RENDER_DEVICE_RESET) TargetsLost = DeviceLost = true;
	return 0;
}

void DestroyGpu()
{
	for (auto &e : RunTexs) SDL_DestroyTexture(e.second.t);
	RunTexs.clear();
	if (GTex) SDL_DestroyTexture(GTex);
	for (SDL_Texture *t : MaskTex) if (t) SDL_DestroyTexture(t);
	if (Scratch) SDL_DestroyTexture(Scratch);
	if (OvT) SDL_DestroyTexture(OvT);
	GTex = Scratch = OvT = nullptr;
	GpuOv = tTVPRect(0, 0, 0, 0);
	MaskTex.clear();
	GTexW = GTexH = 0;
}

// the run's picture as a texture (premultiplied: a layer with straight alpha has its colour times
// alpha here, as the CPU overlay does per pixel)
SDL_Texture *RunTexture(SDL_Renderer *ren, Run &r, double s)
{
	RenderRun(r, s);
	if (r.cpix.empty()) return nullptr;
	RunTex &e = RunTexs[r.serial];
	e.used = RebuildNo;
	if (e.t && e.s == s) return e.t;
	if (e.t) SDL_DestroyTexture(e.t);
	e.s = s;
	e.t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, r.cw, r.ch);
	if (!e.t) return nullptr;
	SDL_SetTextureBlendMode(e.t, PremulBlend());
	SDL_SetTextureScaleMode(e.t, SDL_ScaleModeNearest);
	if (r.premul) SDL_UpdateTexture(e.t, nullptr, r.cpix.data(), r.cw * 4);
	else
	{
		static std::vector<tjs_uint32> pm;
		pm.resize(r.cpix.size());
		for (size_t i = 0; i < pm.size(); i++)
		{
			tjs_uint32 c = r.cpix[i], a = c >> 24;
			pm[i] = !a ? 0 : (a << 24) | ((((c >> 16) & 0xff) * a / 255) << 16) | ((((c >> 8) & 0xff) * a / 255) << 8) | ((c & 0xff) * a / 255);
		}
		SDL_UpdateTexture(e.t, nullptr, pm.data(), r.cw * 4);
	}
	return e.t;
}

} // namespace

// Called from the window's present (src/core/sdl2/SDLApplication.cpp) after the game's picture
// was uploaded into "tex" (from "surf"). Returns true when the overlay is to be drawn (then the
// caller redraws the whole window: the picture, then TVP3dvnHiresDrawOverlay). "full" is set
// when the caller must redraw the whole window although the overlay is off (it just went off).
static bool FrameDumpOn() { static int on = -1; if (on < 0) { const char *e = getenv("KRKR_FRAME_DUMP"); on = e && *e ? 1 : 0; } return on == 1; }
static bool FrameHiresOn = false;

bool TVP3dvnHiresPresent(SDL_Renderer *ren, SDL_Texture *tex, SDL_Surface *surf, bool *full)
{
	Pf.Start();
	bool on = tTVP3dvnHires::Impl::Present(ren, tex, surf, full);
	Pf.End(on);
	FrameHiresOn = on;
	if (FrameDumpOn()) *full = true;   // (every frame through the whole-window redraw, which dumps it)
	return on;
}

// debug: KRKR_FRAME_DUMP=DIR writes every presented frame (the window as drawn, in screen pixels)
// that differs from the one before as DIR/NNNNN_<ms>_<on|off>.ppm (on: hi-res text drawn);
// KRKR_FRAME_DUMP_RECT=x,y,w,h limits it to that part of the window, KRKR_FRAME_DUMP_TIME=from,to
// (ms) to that time. Called before the present.
void TVP3dvnFrameDump(SDL_Renderer *ren)
{
	if (!FrameDumpOn()) return;
	// KRKR_FRAME_DUMP_TIME=from,to: only frames in that time (ms since the start)
	if (const char *e = getenv("KRKR_FRAME_DUMP_TIME"))
	{
		unsigned a = 0, b = ~0u;
		sscanf(e, "%u,%u", &a, &b);
		if (SDL_GetTicks() < a || SDL_GetTicks() > b) return;
	}
	static std::vector<tjs_uint32> last, cur;
	static int seq = 0;
	int ow = 0, oh = 0, lw = 0, lh = 0;
	if (SDL_GetRendererOutputSize(ren, &ow, &oh) != 0) return;
	SDL_Rect r = { 0, 0, ow, oh };
	if (const char *e = getenv("KRKR_FRAME_DUMP_RECT")) sscanf(e, "%d,%d,%d,%d", &r.x, &r.y, &r.w, &r.h);
	if (r.x < 0 || r.y < 0 || r.w <= 0 || r.h <= 0 || r.x + r.w > ow || r.y + r.h > oh) return;
	SDL_RenderGetLogicalSize(ren, &lw, &lh);
	SDL_RenderSetLogicalSize(ren, 0, 0);
	cur.resize((size_t)r.w * r.h);
	int err = SDL_RenderReadPixels(ren, &r, SDL_PIXELFORMAT_ARGB8888, cur.data(), r.w * 4);
	SDL_RenderSetLogicalSize(ren, lw, lh);
	if (err != 0 || cur == last) return;
	last = cur;
	char path[512];
	snprintf(path, sizeof path, "%s/%05d_%u_%s.ppm", getenv("KRKR_FRAME_DUMP"), seq++, (unsigned)SDL_GetTicks(),
		FrameHiresOn ? "on" : "off");
	FILE *f = fopen(path, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", r.w, r.h);
	std::vector<unsigned char> row((size_t)r.w * 3);
	for (int y = 0; y < r.h; y++)
	{
		for (int x = 0; x < r.w; x++)
		{
			tjs_uint32 c = cur[(size_t)y * r.w + x];
			row[x * 3] = (unsigned char)(c >> 16); row[x * 3 + 1] = (unsigned char)(c >> 8); row[x * 3 + 2] = (unsigned char)c;
		}
		fwrite(row.data(), 1, row.size(), f);
	}
	fclose(f);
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

// The parts of each window's picture (surface) changed since the last present, from the window's
// own upload of what changed (src/core/sdl2/SDLApplication.cpp, krkrsdl2-upload.patch): the
// picture changes only through the layers drawing into it, which is what that rectangle collects.
// Present compares the picture with the last one (lastF) only in there.
static std::map<SDL_Surface *, tTVPRect> SurfDirty;
void TVP3dvnHiresSurfaceChanged(SDL_Surface *surf, const tTVPRect &r)
{
	if (!surf || r.is_empty()) return;
	auto f = SurfDirty.find(surf);
	if (f == SurfDirty.end()) SurfDirty[surf] = r;
	else Unite(f->second, r);
}

// first and last+1 pixel where two rows differ (they do somewhere in [x0, x1)), 8 bytes at a time
static void DiffSpan(const tjs_uint32 *a, const tjs_uint32 *b, tjs_int &x0, tjs_int &x1)
{
	while (x1 - x0 >= 2)
	{
		tjs_uint64 p, q;
		memcpy(&p, a + x0, 8); memcpy(&q, b + x0, 8);
		if (p != q) break;
		x0 += 2;
	}
	while (a[x0] == b[x0]) x0++;
	while (x1 - x0 >= 2)
	{
		tjs_uint64 p, q;
		memcpy(&p, a + x1 - 2, 8); memcpy(&q, b + x1 - 2, 8);
		if (p != q) break;
		x1 -= 2;
	}
	while (a[x1 - 1] == b[x1 - 1]) x1--;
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
		static const bool dbg = getenv("KRKR_HIRES_DEBUG") != nullptr;
		std::string why;
		auto note = [&](tTJSNI_BaseLayer *l, const char *what) {
			if (!dbg) return;
			char b[160];
			snprintf(b, sizeof b, " [%s %p %u runs: %s]", l->GetName().AsNarrowStdString().c_str(), (void *)l,
				(unsigned)Layers[l].runs.size(), what);
			why += b;
		};
		for (auto it = Layers.begin(); it != Layers.end(); )
		{
			// (a layer not shown is verified when it is shown again, or blended from: comparing a
			// hidden history page's whole text box every present was most of this phase)
			tTJSNI_BaseLayer *l = it->first;
			LayerRuns &lrs = it->second;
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
				if (c->GetCacheEnabled()) { ok = false; note(l, c == l ? "cached" : c->InTransition ? "parent cached (transition)" : "parent cached"); break; }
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
			if (!Verify(l, lrs)) { Layers.erase(l); continue; }
			primary = p;
			Shown sh;
			sh.layer = l;
			sh.order = l->GetOverallOrderIndex();
			sh.ax = l->ImageLeft; sh.ay = l->ImageTop;
			l->ToPrimaryCoordinates(sh.ax, sh.ay);
			sh.clip = clip;
			sh.opacity = opa;
			tTVPRect ub = Padded(Layers[l].ubox);
			ub.add_offsets(sh.ax, sh.ay);
			if (!TVPIntersectRect(&ub, ub, clip)) { note(l, "text outside"); continue; }
			Unite(U, ub);
			shown.push_back(sh);
			note(l, "shown");
		}
		if (!shown.empty() && primary && !AnyTransition(primary)) active = true;
		else if (!shown.empty()) why += " [transition]";
		if (dbg && why != lastWhy)
		{
			fprintf(stderr, "(3DVN) hires text layers:%s\n", why.c_str());
			lastWhy = why;
		}
	}

	// the overlay on the GPU: at whole multiples (the picture shown with nearest scaling, as the
	// game-size mask and G need), with render targets and custom blend modes
	bool gpu = false;
	if (active)
	{
		static int env = -1;
		if (env < 0) { const char *e = getenv("KRKR_HIRES_CPUOV"); env = e && *e && *e != '0' ? 0 : 1; }
		static bool watching = false;
		if (!watching) { SDL_AddEventWatch(GpuEventWatch, nullptr); watching = true; }
		tjs_int k = (tjs_int)s;
		gpu = env && !GpuBroken && s == (double)k && (lw * k == ow || lh * k == oh) && SDL_RenderTargetSupported(ren);
	}
	if (DeviceLost) { DestroyGpu(); DeviceLost = false; }

	Pf.Lap(Prof::Verify);
	static bool wasActive = false;
	static size_t lastRuns = (size_t)-1, lastShown = (size_t)-1;
	if (Log() && (active != wasActive || (active && (TotalRuns() != lastRuns || shown.size() != lastShown))))
	{
		fprintf(stderr, "(3DVN) hires text: %s, %u runs in %u layers shown, scale %.2f\n",
			active ? "on" : "off", (unsigned)TotalRuns(), (unsigned)shown.size(), s);
		lastRuns = TotalRuns(); lastShown = shown.size();
	}

	// what the text picture depends on besides the game's picture in U: when neither changed since
	// the last present, G, the mask and the overlay are as they were (sameKey: only the runs and
	// layers are as they were). When the layers and their places are the same and U only grew, they
	// are done again only in D: where the game's picture changed and runs were added, changed or
	// removed (each change of a run gives it a new serial; runs keep their order). A change of the layers under U shows in the game's picture, except one wholly
	// under opaque text pixels.
	static std::vector<tjs_uint64> key, lastKey, ser, lastSer, sorted;   // the layers and places; the runs
	static std::vector<tTVPRect> box, lastBox;                            // the runs' boxes on the screen
	static std::vector<tjs_uint32> lastF;   // the game's picture in U last time
	static std::vector<unsigned char> diff, mask, lastMask;   // (step 2)
	static tTVPRect lastU;
	static bool lastOk = false;             // G, the mask and the overlay of last time are complete
	bool sameKey = false, same = false, partial = false;
	tTVPRect D(0, 0, 0, 0);                 // screen (primary) coordinates
	if (active)
	{
		key.clear(); ser.clear(); box.clear();
		tjs_uint64 sbits;
		memcpy(&sbits, &s, sizeof sbits);
		auto put = [](tjs_int64 v) { key.push_back((tjs_uint64)v); };
		key.push_back(sbits); put(lw); put(lh); put(gpu);
		if (TargetsLost && gpu) { TargetsLost = false; lastOk = false; }   // (the overlay target lost its pixels)
		for (const Shown &sh : shown)
		{
			const LayerRuns &lr = Layers[sh.layer];
			put((tjs_int64)(intptr_t)sh.layer); put(sh.order); put(sh.ax); put(sh.ay); put(sh.opacity);
			put(sh.clip.left); put(sh.clip.top); put(sh.clip.right); put(sh.clip.bottom);
			for (const Run &r : lr.runs)
			{
				ser.push_back(r.serial);
				box.push_back(Area(r));
				box.back().add_offsets(sh.ax, sh.ay);
			}
		}
		partial = lastOk && key == lastKey && Contains(U, lastU);   // (U grows with added runs)
		sameKey = partial && U == lastU && ser == lastSer;
		if (partial && !sameKey)
		{
			// the boxes of runs new since last time, and of runs gone since
			auto news = [](const std::vector<tjs_uint64> &a, const std::vector<tTVPRect> &ab,
				const std::vector<tjs_uint64> &b, const tTVPRect &u, tTVPRect &d) {
				sorted.assign(b.begin(), b.end());
				std::sort(sorted.begin(), sorted.end());
				for (size_t i = 0; i < a.size(); i++)
				{
					tTVPRect r;
					if (!std::binary_search(sorted.begin(), sorted.end(), a[i]) && TVPIntersectRect(&r, ab[i], u)) Unite(d, r);
				}
			};
			news(ser, box, lastSer, U, D);
			news(lastSer, lastBox, ser, U, D);
		}
		// lastF: the game's picture in FU (of surface FSurf) as of the last comparison; since then it
		// changed only in SurfDirty[surf]
		static tTVPRect FU(0, 0, 0, 0);
		static SDL_Surface *FSurf = nullptr;
		tTVPRect FCmp = U;   // where the picture is compared (screen coordinates)
		bool fKnown = FSurf == surf && FU == lastU && lastF.size() == (size_t)lastU.get_width() * lastU.get_height();
		if (partial && U != lastU)
		{
			// U grew: its new part is new, the rest moves to U's layout
			const tTVPRect strips[4] = { tTVPRect(U.left, U.top, U.right, lastU.top), tTVPRect(U.left, lastU.bottom, U.right, U.bottom),
				tTVPRect(U.left, lastU.top, lastU.left, lastU.bottom), tTVPRect(lastU.right, lastU.top, U.right, lastU.bottom) };
			if (fKnown) FCmp = tTVPRect(0, 0, 0, 0);
			for (const tTVPRect &r : strips) if (!r.is_empty()) { Unite(D, r); if (fKnown) Unite(FCmp, r); }
			Regrid(lastF, lastU, U); Regrid(GRows, lastU, U); Regrid(diff, lastU, U); Regrid(mask, lastU, U);
		}
		else if (fKnown && U == lastU) FCmp = tTVPRect(0, 0, 0, 0);
		if (fKnown && (U == lastU || partial))
		{
			auto d = SurfDirty.find(surf);
			tTVPRect c;
			if (d != SurfDirty.end() && TVPIntersectRect(&c, d->second, U)) Unite(FCmp, c);
		}
		SurfDirty.erase(surf);
		lastU = U;
		key.swap(lastKey); ser.swap(lastSer); box.swap(lastBox);
		tjs_int fw = U.get_width(), fh = U.get_height();
		same = sameKey;
		if (lastF.size() != (size_t)fw * fh) { lastF.assign((size_t)fw * fh, 0); same = partial = false; FCmp = U; }
		FSurf = surf; FU = U;
		tjs_int cx0 = FCmp.left - U.left, cw = FCmp.get_width();
		for (tjs_int y = FCmp.top - U.top; y < FCmp.bottom - U.top; y++)
		{
			const tjs_uint32 *f = (const tjs_uint32 *)((const Uint8 *)surf->pixels + (U.top + y) * surf->pitch) + U.left;
			tjs_uint32 *l = &lastF[(size_t)y * fw];
			if (!memcmp(l + cx0, f + cx0, cw * 4)) continue;
			tjs_int x0 = cx0, x1 = cx0 + cw;
			DiffSpan(l, f, x0, x1);
			Unite(D, tTVPRect(U.left + x0, U.top + y, U.left + x1, U.top + y + 1));
			memcpy(l + x0, f + x0, (x1 - x0) * 4);
			same = false;
		}
		if (getenv("KRKR_HIRES_DUMP"))   // debug: the picture outside FCmp is as last time
			for (tjs_int y = 0; y < fh; y++)
				if (memcmp(&lastF[(size_t)y * fw], (const Uint8 *)surf->pixels + (U.top + y) * surf->pitch + U.left * 4, fw * 4))
				{
					fprintf(stderr, "(3DVN) hires BAD: the picture changed outside its changed part (row %d)\n", (int)(U.top + y));
					memcpy(&lastF[(size_t)y * fw], (const Uint8 *)surf->pixels + (U.top + y) * surf->pitch + U.left * 4, fw * 4);
				}
		if (partial && D.is_empty()) same = true;   // runs added outside U
	}

	// the texture holds G in PrevU from last time: back to the game's picture there (unless G
	// goes there again)
	if (!PrevU.is_empty() && !(active && PrevU == U && !gpu))
	{
		SDL_Rect r = { PrevU.left, PrevU.top, PrevU.get_width(), PrevU.get_height() };
		SDL_UpdateTexture(tex, &r, (const Uint8 *)surf->pixels + PrevU.top * surf->pitch + PrevU.left * 4, surf->pitch);
		PrevU = tTVPRect(0, 0, 0, 0);
	}
	if (!active)
	{
		if (getenv("KRKR_HIRES_TRACE") && wasActive) fprintf(stderr, "(3DVN) hires trace %u: off\n", (unsigned)SDL_GetTicks());
		*full = wasActive;
		wasActive = false;
		lastOk = false;
		GpuOn = false;
		return false;
	}
	wasActive = true;
	GpuOn = gpu;
	if (same)
	{
		if (getenv("KRKR_HIRES_TRACE")) fprintf(stderr, "(3DVN) hires trace %u: same\n", (unsigned)SDL_GetTicks());
		// the texture got the game's picture again: G again; the overlay is as it was (on the GPU
		// G has a texture of its own: nothing to do)
		if (!gpu)
		{
			SDL_Rect r = { U.left, U.top, U.get_width(), U.get_height() };
			SDL_UpdateTexture(tex, &r, GRows.data(), U.get_width() * 4);
			PrevU = U;
		}
		Pf.skipped++;
		return true;
	}
	lastOk = false;
	Pf.partial += partial;

	// 1. G: the screen in U composed with the text-free layers
	if (!G || (tjs_int)G->GetWidth() != lw || (tjs_int)G->GetHeight() != lh)
	{
		delete G;
		G = new tTVPBaseBitmap(lw, lh, 32);
	}
	// the text layers' pixels swapped for their text-free ones (or the marker colour, 1b) only in
	// the part of their text box that composing "area" reads (each screen pixel is composed from
	// the layers' pixels at that place): a present that redoes a character's box no longer copies
	// the whole text box three times
	static std::vector<std::vector<tjs_uint32>> saved;   // (buffers kept from frame to frame)
	static std::vector<tTVPRect> savedAt;                // where (image coordinates; empty: nothing)
	saved.resize(shown.size());
	savedAt.assign(shown.size(), tTVPRect(0, 0, 0, 0));
	auto swapIn = [&](const tTVPRect &area, bool marker) {
		for (size_t i = 0; i < shown.size(); i++)
		{
			LayerRuns &lr = Layers[shown[i].layer];
			tTVPRect a = area, p;
			a.add_offsets(-shown[i].ax, -shown[i].ay);
			if (!TVPIntersectRect(&p, a, lr.ubox)) { savedAt[i] = tTVPRect(0, 0, 0, 0); continue; }
			savedAt[i] = p;
			tTVPBaseBitmap *img = shown[i].layer->MainImage;
			ReadPatch(img, p, saved[i]);
			tjs_int uw = lr.ubox.get_width(), pw = p.get_width();
			for (tjs_int y = p.top; y < p.bottom; y++)
			{
				tjs_uint32 *d = (tjs_uint32 *)img->GetScanLineForWrite(y) + p.left;
				if (marker) std::fill(d, d + pw, MarkColour(i));
				else memcpy(d, &lr.textfree[(size_t)(y - lr.ubox.top) * uw + (p.left - lr.ubox.left)], pw * 4);
			}
		}
	};
	auto swapOut = [&]() {
		for (size_t i = 0; i < shown.size(); i++)
			if (!savedAt[i].is_empty()) WritePatch(shown[i].layer->MainImage, savedAt[i], saved[i]);
	};
	swapIn(partial ? D : U, false);
	try
	{
		tGDrawable d(G);
		tTVPComplexRect region;
		region.Or(partial ? D : U);
		primary->InternalComplete2(region, &d);
	}
	catch (...)
	{
		swapOut();
		throw;
	}
	swapOut();
	Pf.Lap(Prof::Compose);

	// 1b. W: where layers above a text layer overlap its text (Rcov), the screen composed again with
	// each text layer's text box filled with its own colour: where that colour comes out unchanged
	// the text is uncovered; elsewhere in R a menu, dialog or fading screen is over it (maybe
	// translucent: F still differs from G there) and the game's own pixels are shown, no overlay.
	// wl[i] is the layer of colour i; wid: per pixel of U the uncovered layer's index, 0xff for
	// "outside R" (nothing above), 0xfe for covered.
	std::vector<tTJSNI_BaseLayer *> wl;
	tTVPRect Rcov(0, 0, 0, 0);   // ("R" in the menus branch; R is the redo area of a partial present)
	for (size_t i = 0; i < shown.size(); i++)
	{
		wl.push_back(shown[i].layer);
		tTVPRect ub = Layers[shown[i].layer].ubox;
		ub.add_offsets(shown[i].ax, shown[i].ay);
		if (TVPIntersectRect(&ub, ub, shown[i].clip) && TVPIntersectRect(&ub, ub, U))
			Above(primary, shown[i].order, ub, Rcov);
	}
	// (kept from present to present: 0xff outside widSet, where it was last written; only that
	// part is set back)
	static std::vector<unsigned char> wid;
	static tTVPRect widSet(0, 0, 0, 0);       // (U's coordinates)
	tTVPRect CB(0, 0, 0, 0);                  // covered pixels (0xfe) are in here (screen coordinates)
	{
		tjs_int uw0 = U.get_width();
		if (wid.size() != (size_t)uw0 * U.get_height()) wid.assign((size_t)uw0 * U.get_height(), 0xff);
		else
			for (tjs_int y = widSet.top; y < widSet.bottom; y++)
				memset(&wid[(size_t)y * uw0 + widSet.left], 0xff, widSet.get_width());
		widSet = tTVPRect(0, 0, 0, 0);
	}
	if (!Rcov.is_empty() && wl.size() < 0xfe)
	{
		static tTVPBaseBitmap *W = nullptr;
		if (!W || (tjs_int)W->GetWidth() != lw || (tjs_int)W->GetHeight() != lh)
		{
			delete W;
			W = new tTVPBaseBitmap(lw, lh, 32);
		}
		swapIn(Rcov, true);
		// The text layers (and their parents) composed at full opacity here: a text layer fading by
		// its own opacity (G-Senjou's music title fades in and out) let what is under it into its
		// marker, which then counted as covered: its text was shown as the game's (scaled) for the
		// fade, and the text changed shape and place when the fade began. The overlay is drawn at
		// the layers' opacity anyway; what is above them still covers. (Set without Update: put
		// back right after; nothing else reads it in between.)
		std::vector<std::pair<tTJSNI_BaseLayer *, tjs_int>> opas;
		for (size_t i = 0; i < shown.size(); i++)
			for (tTJSNI_BaseLayer *c = shown[i].layer; c && c != primary; c = c->Parent)
				if (c->Opacity != 255) { opas.push_back(std::make_pair(c, c->Opacity)); c->Opacity = 255; }
		auto opasBack = [&]() { for (size_t i = opas.size(); i-- > 0; ) opas[i].first->Opacity = opas[i].second; };
		try
		{
			tGDrawable d(W);
			tTVPComplexRect region;
			region.Or(Rcov);
			primary->InternalComplete2(region, &d);
		}
		catch (...)
		{
			opasBack();
			swapOut();
			throw;
		}
		opasBack();
		swapOut();
		tjs_int uw0 = U.get_width();
		// (a pixel that is a marker colour exactly is that layer's, unless an earlier marker is near
		// it as well: checked once per set of markers)
		static std::vector<tjs_uint32> mk;
		static bool exactOk = false;
		if (mk.size() != wl.size())
		{
			mk.resize(wl.size());
			for (size_t i = 0; i < wl.size(); i++) mk[i] = MarkColour(i) & 0xffffff;
			exactOk = true;
			for (size_t i = 0; i < wl.size(); i++)
				for (size_t j = 0; j < i; j++)
					if (Near(mk[i], mk[j])) exactOk = false;
		}
		tjs_int cx0 = Rcov.right, cx1 = Rcov.left, cy0 = Rcov.bottom, cy1 = Rcov.top;
		for (tjs_int y = Rcov.top; y < Rcov.bottom; y++)
		{
			const tjs_uint32 *w = (const tjs_uint32 *)W->GetScanLine(y);
			unsigned char *wr = &wid[(size_t)(y - U.top) * uw0];
			for (tjs_int x = Rcov.left; x < Rcov.right; x++)
			{
				tjs_uint32 c = w[x] & 0xffffff;
				unsigned char k = 0xfe;
				size_t i = 0;
				if (exactOk)
					for (; i < mk.size(); i++)
						if (c == mk[i]) break;
				if (i < mk.size()) k = (unsigned char)i;
				else
					for (i = 0; i < mk.size(); i++)
						if (Near(c, mk[i])) { k = (unsigned char)i; break; }
				wr[x - U.left] = k;
				if (k == 0xfe)
				{
					cx0 = std::min(cx0, x); cx1 = std::max(cx1, x + 1);
					cy0 = std::min(cy0, y); cy1 = std::max(cy1, y + 1);
				}
			}
		}
		if (cx0 < cx1) CB = tTVPRect(cx0, cy0, cx1, cy1);
		widSet = Rcov;
		widSet.add_offsets(-U.left, -U.top);
	}
	if (getenv("KRKR_HIRES_DEBUG"))
	{
		static std::string last;
		size_t cov = 0;
		for (unsigned char k : wid) cov += k == 0xfe;
		char b[160];
		snprintf(b, sizeof b, "(3DVN) hires text: above the text %d,%d-%d,%d, covered %u px\n",
			(int)Rcov.left, (int)Rcov.top, (int)Rcov.right, (int)Rcov.bottom, (unsigned)cov);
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
				std::vector<tjs_uint32> cur;
				ReadPatch(shown[i].layer->MainImage, lr.ubox, cur);
				std::vector<tjs_uint32> a1(cur.size()), a2(cur.size());
				for (size_t k = 0; k < a1.size(); k++) { a1[k] = (cur[k] >> 24) * 0x010101; a2[k] = (lr.textfree[k] >> 24) * 0x010101; }
				char n[32];
				snprintf(n, sizeof n, "BADL%u_A", (unsigned)i);
				DumpPPM(n, a1.data(), lr.ubox.get_width(), lr.ubox.get_height(), lr.ubox.get_width());
				snprintf(n, sizeof n, "BADL%u_tfA", (unsigned)i);
				DumpPPM(n, a2.data(), lr.ubox.get_width(), lr.ubox.get_height(), lr.ubox.get_width());
			}
		}
	}

	Pf.Lap(Prof::Dump);

	// 2. where the text shows: F and G differ (widened by a pixel)
	tjs_int uw = U.get_width(), uh = U.get_height();
	// (in U's coordinates) diff again in R, the mask in M: R widened by a pixel (all of U when not partial)
	tTVPRect R = partial ? D : U, M;
	R.add_offsets(-U.left, -U.top);
	TVPIntersectRect(&M, tTVPRect(R.left - 1, R.top - 1, R.right + 1, R.bottom + 1), tTVPRect(0, 0, uw, uh));
	diff.resize((size_t)uw * uh);
	mask.resize((size_t)uw * uh);
	for (tjs_int y = R.top; y < R.bottom; y++)
	{
		const tjs_uint32 *f = (const tjs_uint32 *)((const Uint8 *)surf->pixels + (U.top + y) * surf->pitch) + U.left;
		const tjs_uint32 *g = (const tjs_uint32 *)G->GetScanLine(U.top + y) + U.left;
		for (tjs_int x = R.left; x < R.right; x++) diff[(size_t)y * uw + x] = ((f[x] ^ g[x]) & 0xffffff) != 0;
	}
	// (the mask in M: the diff widened by a pixel, as rows widened sideways (hz), then ORed
	// with the rows above and below)
	{
		static std::vector<unsigned char> hz;
		tjs_int mw = M.get_width(), y0 = std::max<tjs_int>(0, M.top - 1), y1 = std::min(uh, M.bottom + 1);
		hz.assign((size_t)mw * std::max<tjs_int>(0, y1 - y0), 0);
		for (tjs_int y = y0; y < y1; y++)
		{
			const unsigned char *d = &diff[(size_t)y * uw];
			unsigned char *h = &hz[(size_t)(y - y0) * mw] - M.left;
			// (the edges of U apart: the loop in between has no conditions)
			tjs_int a = std::max<tjs_int>(M.left, 1), b = std::min<tjs_int>(M.right, uw - 1);
			for (tjs_int x = M.left; x < std::min(a, M.right); x++)
				h[x] = d[x] | (x > 0 ? d[x - 1] : 0) | (x + 1 < uw ? d[x + 1] : 0);
			for (tjs_int x = a; x < b; x++) h[x] = d[x] | d[x - 1] | d[x + 1];
			for (tjs_int x = std::max(a, b); x < M.right; x++)
				h[x] = d[x] | (x > 0 ? d[x - 1] : 0) | (x + 1 < uw ? d[x + 1] : 0);
		}
		for (tjs_int y = M.top; y < M.bottom; y++)
		{
			unsigned char *m = &mask[(size_t)y * uw + M.left];
			const unsigned char *h = &hz[(size_t)(y - y0) * mw];
			const unsigned char *ha = y - 1 >= y0 ? h - mw : nullptr, *hb = y + 1 < y1 ? h + mw : nullptr;
			if (ha && hb) for (tjs_int x = 0; x < mw; x++) m[x] = h[x] | ha[x] | hb[x];
			else if (ha) for (tjs_int x = 0; x < mw; x++) m[x] = h[x] | ha[x];
			else if (hb) for (tjs_int x = 0; x < mw; x++) m[x] = h[x] | hb[x];
			else memcpy(m, h, mw);
		}
	}
	// debug: done again in all of U, the diff and the mask are the same
	bool check = partial && getenv("KRKR_HIRES_DUMP");
	if (check)
	{
		std::vector<unsigned char> d2((size_t)uw * uh), m2((size_t)uw * uh, 0);
		for (tjs_int y = 0; y < uh; y++)
		{
			const tjs_uint32 *f = (const tjs_uint32 *)((const Uint8 *)surf->pixels + (U.top + y) * surf->pitch) + U.left;
			const tjs_uint32 *g = (const tjs_uint32 *)G->GetScanLine(U.top + y) + U.left;
			for (tjs_int x = 0; x < uw; x++) d2[(size_t)y * uw + x] = ((f[x] ^ g[x]) & 0xffffff) != 0;
		}
		for (tjs_int y = 0; y < uh; y++)
			for (tjs_int x = 0; x < uw; x++)
				if (d2[(size_t)y * uw + x])
					for (tjs_int yy = std::max<tjs_int>(0, y - 1); yy <= std::min(uh - 1, y + 1); yy++)
						for (tjs_int xx = std::max<tjs_int>(0, x - 1); xx <= std::min(uw - 1, x + 1); xx++)
							m2[(size_t)yy * uw + xx] = 1;
		if (d2 != diff || m2 != mask) fprintf(stderr, "(3DVN) hires BAD: partial diff/mask differ\n");
	}
	Pf.Lap(Prof::Mask);

	// 3. the texture shows G in U
	{
		// krkr bitmaps are bottom-up: GetScanLine(y + 1) is *before* GetScanLine(y) in memory, so the
		// rows are gathered top-down (uploading from GetScanLine(U.top) with the pitch sent the rows
		// above U, never composed this frame: stale pictures in the text box)
		std::vector<tjs_uint32> &rows = GRows;
		rows.resize((size_t)uw * uh);
		// (the rest is as last time; but where text is or was covered the rows hold the game's
		// pixels, so then all of U comes from G again: G itself is valid in all of U)
		// (the rows hold the game's pixels where text is covered: done again where text is or was
		// covered last time, CB and lastCB)
		static tTVPRect lastCB(0, 0, 0, 0);
		bool cov = !CB.is_empty();
		tTVPRect RR = R;
		for (const tTVPRect &cb : { CB, lastCB })
		{
			tTVPRect c;
			if (TVPIntersectRect(&c, cb, U)) { c.add_offsets(-U.left, -U.top); Unite(RR, c); }
		}
		lastCB = CB;
		bool newG = false;
		if (gpu && (!GTex || GTexW != lw || GTexH != lh))
		{
			DestroyGpu();
			GTex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STREAMING, lw, lh);
			if (GTex) SDL_SetTextureScaleMode(GTex, SDL_ScaleModeNearest);
			GTexW = lw; GTexH = lh;
			newG = true;
		}
		if (gpu && !GTex) { GpuBroken = true; GpuOn = false; lastOk = false; wasActive = false; *full = true; return false; }
		if (newG) RR = tTVPRect(0, 0, uw, uh);
		for (tjs_int y = RR.top; y < RR.bottom; y++)
			memcpy(&rows[(size_t)y * uw + RR.left], (const tjs_uint32 *)G->GetScanLine(U.top + y) + U.left + RR.left, RR.get_width() * 4);
		if (cov)   // covered text: the game's pixels
			for (tjs_int y = CB.top - U.top; y < CB.bottom - U.top; y++)
			{
				const tjs_uint32 *f = (const tjs_uint32 *)((const Uint8 *)surf->pixels + (U.top + y) * surf->pitch) + U.left;
				for (tjs_int x = CB.left - U.left; x < CB.right - U.left; x++)
					if (wid[(size_t)y * uw + x] == 0xfe) rows[(size_t)y * uw + x] = f[x];
			}
		if (gpu)
		{
			// only what changed, into G's own texture
			if (!RR.is_empty())
			{
				SDL_Rect r = { U.left + RR.left, U.top + RR.top, RR.get_width(), RR.get_height() };
				SDL_UpdateTexture(GTex, &r, &rows[(size_t)RR.top * uw + RR.left], uw * 4);
			}
			GpuU = U;
		}
		else
		{
			SDL_Rect r = { U.left, U.top, uw, uh };
			SDL_UpdateTexture(tex, &r, rows.data(), uw * 4);
			PrevU = U;
		}
	}
	if (check && CB.is_empty())   // (covered text: the rows hold the game's pixels there)
		for (tjs_int y = 0; y < uh; y++)
			if (memcmp(&GRows[(size_t)y * uw], (const tjs_uint32 *)G->GetScanLine(U.top + y) + U.left, uw * 4))
			{
				fprintf(stderr, "(3DVN) hires BAD: partial G rows differ\n");
				break;
			}
	Pf.Lap(Prof::UploadG);

	// 4. the text at the screen's resolution
	tjs_int pw = (tjs_int)std::lround(lw * s), ph = (tjs_int)std::lround(lh * s);
	bool newOverlay = !gpu && (!Overlay || OvW != pw || OvH != ph);
	if (newOverlay)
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
	// same runs where the text shows as last time: the overlay is as it was
	// (compared only in M when only that part of the mask was made again; lastMask is the mask
	// as of the last comparison)
	static bool lastMaskOk = false;
	bool sameMask = true;
	if (!lastMaskOk || !partial || lastMask.size() != mask.size())
	{
		sameMask = lastMaskOk && mask == lastMask;
		if (!sameMask) lastMask = mask;
	}
	else
		for (tjs_int y = M.top; y < M.bottom; y++)
		{
			size_t o = (size_t)y * uw + M.left;
			if (memcmp(&mask[o], &lastMask[o], M.get_width())) { memcpy(&lastMask[o], &mask[o], M.get_width()); sameMask = false; }
		}
	lastMaskOk = true;
	// and the same text covered by layers above (1b): closing G-Senjou's Config, the fading screen
	// covered the text, then the mask stopped changing before the fade ended and the overlay kept
	// the text cut away (the page showed without its text until the next click)
	// (wid is 0xff outside widSet, lastWid outside lastWidSet: compared in both)
	static std::vector<unsigned char> lastWid;
	static tTVPRect lastWidSet(0, 0, 0, 0);
	bool sameWid = true;
	if (lastWid.size() != wid.size()) { lastWid = wid; lastWidSet = widSet; sameWid = false; }
	else
	{
		tTVPRect c = widSet;
		Unite(c, lastWidSet);
		for (tjs_int y = c.top; y < c.bottom; y++)
		{
			size_t o = (size_t)y * uw + c.left;
			if (memcmp(&wid[o], &lastWid[o], c.get_width())) { memcpy(&lastWid[o], &wid[o], c.get_width()); sameWid = false; }
		}
		if (!sameWid) lastWidSet = widSet;
	}
	if (getenv("KRKR_HIRES_TRACE"))
	{
		size_t mk = 0;
		for (unsigned char c : mask) mk += c;
		fprintf(stderr, "(3DVN) hires trace %u: U %d,%d-%d,%d partial %d sameKey %d sameMask %d D %d,%d-%d,%d Rcov %d,%d-%d,%d mask %u PrevOv %d,%d-%d,%d\n",
			(unsigned)SDL_GetTicks(), (int)U.left, (int)U.top, (int)U.right, (int)U.bottom, (int)partial, (int)sameKey, (int)sameMask,
			(int)D.left, (int)D.top, (int)D.right, (int)D.bottom, (int)Rcov.left, (int)Rcov.top, (int)Rcov.right, (int)Rcov.bottom,
			(unsigned)mk, (int)PrevOv.left, (int)PrevOv.top, (int)PrevOv.right, (int)PrevOv.bottom);
	}
	if (gpu)
	{
		const tjs_int k = (tjs_int)s;
		bool fresh = false;   // a texture (re)made: masks and overlay drawn whole
		auto target = [&](SDL_Texture *&t) {
			if (t)
			{
				int w = 0, h = 0;
				SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
				if (w == pw && h == ph) return true;
				SDL_DestroyTexture(t);
			}
			t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, pw, ph);
			if (!t) return false;
			fresh = true;
			SDL_SetTextureScaleMode(t, SDL_ScaleModeNearest);
			return SDL_SetTextureBlendMode(t, PremulBlend()) == 0;
		};
		bool ok = target(OvT) && (shown.size() < 2 || target(Scratch));
		while (ok && MaskTex.size() < wl.size())
		{
			SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, lw, lh);
			if (t) MaskTex.push_back(t);
			ok = t && SDL_SetTextureBlendMode(t, MaskBlend()) == 0;
			if (t) SDL_SetTextureScaleMode(t, SDL_ScaleModeNearest);
			fresh = true;
		}
		if (!ok)
		{
			if (Log()) fprintf(stderr, "(3DVN) hires text: no overlay on the GPU (%s): on the CPU\n", SDL_GetError());
			DestroyGpu();
			GpuBroken = true; GpuOn = false; wasActive = false; lastOk = false; *full = true;
			return false;
		}
		// the masks, per text layer: where its text shows (in M when only the mask changed there)
		static tTVPRect maskU;
		if (fresh || !sameMask || !sameWid || maskU != U)
		{
			tTVPRect MR = (fresh || !sameWid || maskU != U || !partial) ? tTVPRect(0, 0, uw, uh) : M;
			maskU = U;
			static std::vector<tjs_uint32> mrow;
			tjs_int mw = MR.get_width(), mh = MR.get_height();
			mrow.resize((size_t)mw * mh);
			for (size_t i = 0; i < wl.size() && mw > 0 && mh > 0; i++)
			{
				for (tjs_int y = 0; y < mh; y++)
				{
					const unsigned char *mk = &mask[(size_t)(MR.top + y) * uw + MR.left], *wk = &wid[(size_t)(MR.top + y) * uw + MR.left];
					tjs_uint32 *o = &mrow[(size_t)y * mw];
					const unsigned char me = (unsigned char)i;
					for (tjs_int x = 0; x < mw; x++)
						o[x] = 0u - (tjs_uint32)((mk[x] != 0) & ((wk[x] == 0xff) | (wk[x] == me)));
				}
				SDL_Rect r = { U.left + MR.left, U.top + MR.top, mw, mh };
				SDL_UpdateTexture(MaskTex[i], &r, mrow.data(), mw * 4);
			}
		}
		Pf.Lap(Prof::UploadOv);
		if (sameKey && sameMask && sameWid && !fresh)
		{
			lastOk = true;
			return true;
		}
		// the overlay drawn again: per layer its runs (into the overlay itself for the first, else
		// into the scratch target), times its mask, over the overlay
		RebuildNo++;
		std::sort(shown.begin(), shown.end(), [](const Shown &a, const Shown &b) { return a.order < b.order; });
		struct Piece { SDL_Texture *t; SDL_Rect src, dst; Uint8 op; };
		static std::vector<Piece> pieces;
		static std::vector<size_t> firstPiece;
		static std::vector<tTVPRect> la;
		pieces.clear(); firstPiece.assign(shown.size() + 1, 0); la.assign(shown.size(), tTVPRect(0, 0, 0, 0));
		tTVPRect cur(0, 0, 0, 0);
		for (size_t j = 0; j < shown.size(); j++)
		{
			const Shown &sh = shown[j];
			firstPiece[j] = pieces.size();
			for (Run &r : Layers[sh.layer].runs)
			{
				tTVPRect ar = Area(r);
				ar.add_offsets(sh.ax, sh.ay);
				if (!TVPIntersectRect(&ar, ar, sh.clip) || !TVPIntersectRect(&ar, ar, U)) continue;
				SDL_Texture *t = RunTexture(ren, r, s);
				if (!t) continue;
				// (as the CPU overlay: screen pixels X with floor(X / s) inside ar)
				tjs_int X0 = ar.left * k, X1 = std::min(pw, ar.right * k), Y0 = ar.top * k, Y1 = std::min(ph, ar.bottom * k);
				tjs_int bx = sh.ax * k + r.cx0, by = sh.ay * k + r.cy0;
				X0 = std::max(X0, bx); Y0 = std::max(Y0, by);
				X1 = std::min(X1, bx + r.cw); Y1 = std::min(Y1, by + r.ch);
				if (X0 >= X1 || Y0 >= Y1) continue;
				Piece p;
				p.t = t;
				p.src = { X0 - bx, Y0 - by, X1 - X0, Y1 - Y0 };
				p.dst = { X0, Y0, X1 - X0, Y1 - Y0 };
				p.op = (Uint8)sh.opacity;
				pieces.push_back(p);
				Unite(la[j], tTVPRect(X0, Y0, X1, Y1));
			}
			if (la[j].is_empty()) continue;
			// whole game pixels (the mask's)
			la[j] = tTVPRect(la[j].left / k * k, la[j].top / k * k, (la[j].right + k - 1) / k * k, (la[j].bottom + k - 1) / k * k);
			Unite(cur, la[j]);
		}
		firstPiece[shown.size()] = pieces.size();
		// drawn again only in A (target pixels) when only runs or the mask in M changed (typing):
		// M on the screen and a game pixel around it, if the overlay's area grew only in there
		static tTVPRect ovU;
		tTVPRect A(0, 0, pw, ph);
		bool gpart = partial && sameWid && !fresh && ovU == U && !GpuOv.is_empty();
		ovU = U;
		if (gpart)
		{
			A = tTVPRect((M.left + U.left - 1) * k, (M.top + U.top - 1) * k, (M.right + U.left + 1) * k, (M.bottom + U.top + 1) * k);
			TVPIntersectRect(&A, A, tTVPRect(0, 0, pw, ph));
			const tTVPRect &o = GpuOv;
			const tTVPRect grown[4] = { tTVPRect(cur.left, cur.top, cur.right, std::min(cur.bottom, o.top)),
				tTVPRect(cur.left, std::max(cur.top, o.bottom), cur.right, cur.bottom),
				tTVPRect(cur.left, std::max(cur.top, o.top), std::min(cur.right, o.left), std::min(cur.bottom, o.bottom)),
				tTVPRect(std::max(cur.left, o.right), std::max(cur.top, o.top), cur.right, std::min(cur.bottom, o.bottom)) };
			for (const tTVPRect &g : grown)
				if (g.left < g.right && g.top < g.bottom && !Contains(A, g)) gpart = false;
			if (!gpart) A = tTVPRect(0, 0, pw, ph);
		}
		const SDL_Rect clip = { A.left, A.top, A.get_width(), A.get_height() };
		Pf.Lap(Prof::Overlay);
		Uint8 dr, dg, db, da;
		SDL_BlendMode dbm;
		SDL_GetRenderDrawColor(ren, &dr, &dg, &db, &da);
		SDL_GetRenderDrawBlendMode(ren, &dbm);
		SDL_SetRenderTarget(ren, OvT);
		SDL_RenderSetClipRect(ren, &clip);   // (each target has its own clip: set again after a switch)
		SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
		if (!cur.is_empty())
		{
			SDL_Rect cr = { cur.left, cur.top, cur.get_width(), cur.get_height() };
			SDL_RenderFillRect(ren, &cr);
		}
		bool first = true;
		for (size_t j = 0; j < shown.size(); j++)
		{
			tTVPRect lj;
			if (!TVPIntersectRect(&lj, la[j], A)) continue;
			SDL_Rect a = { la[j].left, la[j].top, la[j].get_width(), la[j].get_height() };
			if (!first)
			{
				SDL_SetRenderTarget(ren, Scratch);
				SDL_RenderSetClipRect(ren, &clip);
				SDL_RenderFillRect(ren, &a);
			}
			for (size_t q = firstPiece[j]; q < firstPiece[j + 1]; q++)
			{
				const Piece &p = pieces[q];
				if (p.dst.x >= A.right || p.dst.y >= A.bottom || p.dst.x + p.dst.w <= A.left || p.dst.y + p.dst.h <= A.top) continue;
				SDL_SetTextureColorMod(p.t, p.op, p.op, p.op);
				SDL_SetTextureAlphaMod(p.t, p.op);
				SDL_RenderCopy(ren, p.t, &p.src, &p.dst);
			}
			size_t me = std::find(wl.begin(), wl.end(), shown[j].layer) - wl.begin();
			SDL_Rect mg = { a.x / k, a.y / k, a.w / k, a.h / k };
			SDL_RenderCopy(ren, MaskTex[me], &mg, &a);
			if (!first)
			{
				SDL_SetRenderTarget(ren, OvT);
				SDL_RenderSetClipRect(ren, &clip);
				SDL_RenderCopy(ren, Scratch, &a, &a);
			}
			first = false;
		}
		SDL_RenderSetClipRect(ren, nullptr);
		SDL_SetRenderTarget(ren, nullptr);
		SDL_SetRenderDrawColor(ren, dr, dg, db, da);
		SDL_SetRenderDrawBlendMode(ren, dbm);
		// run pictures not drawn this time: gone (or hidden; made again when needed)
		for (auto it = RunTexs.begin(); it != RunTexs.end(); )
		{
			if (it->second.used == RebuildNo) { ++it; continue; }
			if (it->second.t) SDL_DestroyTexture(it->second.t);
			it = RunTexs.erase(it);
		}
		GpuOv = cur;
		Pf.Lap(Prof::UploadOv);
		lastOk = true;
		return true;
	}
	if (sameKey && sameMask && sameWid && !newOverlay)
	{
		lastOk = true;
		return true;
	}
	// partial: drawn again only in O, the screen pixels on M (and one more around them)
	tTVPRect O(0, 0, pw, ph);
	bool ovPartial = partial && !newOverlay && sameWid;
	if (ovPartial)
		TVPIntersectRect(&O, O, tTVPRect((tjs_int)std::ceil((M.left + U.left) * s) - 1, (tjs_int)std::ceil((M.top + U.top) * s) - 1,
			(tjs_int)std::ceil((M.right + U.left) * s) + 1, (tjs_int)std::ceil((M.bottom + U.top) * s) + 1));
	static std::vector<tjs_uint32> ovCheck;   // debug: the overlay drawn in O, to compare
	bool ovChecking = false;
ovAgain:
	tTVPRect clr = ovPartial ? O : PrevOv;
	for (tjs_int y = clr.top; y < clr.bottom; y++)
		memset(&OvBuf[(size_t)y * pw + clr.left], 0, clr.get_width() * 4);
	tTVPRect cur = ovPartial ? PrevOv : tTVPRect(0, 0, 0, 0);
	std::sort(shown.begin(), shown.end(), [](const Shown &a, const Shown &b) { return a.order < b.order; });
	for (const Shown &sh : shown)
	{
		unsigned char me = (unsigned char)(std::find(wl.begin(), wl.end(), sh.layer) - wl.begin());
		for (Run &r : Layers[sh.layer].runs)
		{
			tTVPRect ar = Area(r);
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
			X0 = std::max(X0, O.left); Y0 = std::max(Y0, O.top);
			X1 = std::min(X1, O.right); Y1 = std::min(Y1, O.bottom);
			if (X0 >= X1 || Y0 >= Y1) continue;
			Unite(cur, tTVPRect(X0, Y0, X1, Y1));
			// (the game column of each screen column worked out once, not per row)
			static std::vector<tjs_int> lxs;
			lxs.resize(X1 - X0);
			for (tjs_int X = X0; X < X1; X++) lxs[X - X0] = (tjs_int)(X / s) - U.left;
			for (tjs_int Y = Y0; Y < Y1; Y++)
			{
				tjs_int ly = (tjs_int)(Y / s) - U.top;
				if (ly < 0 || ly >= uh) continue;
				const tjs_uint32 *src = &r.cpix[(size_t)(Y - by) * r.cw];
				tjs_uint32 *dst = &OvBuf[(size_t)Y * pw];
				for (tjs_int X = X0; X < X1; X++)
				{
					tjs_int lx = lxs[X - X0];
					if (lx < 0 || lx >= uw || !mask[(size_t)ly * uw + lx]) continue;
					unsigned char wk = wid[(size_t)ly * uw + lx];
					if (wk != 0xff && wk != me) continue;   // covered (1b)
					tjs_uint32 c = src[X - bx];
					tjs_uint32 a = (c >> 24) * sh.opacity / 255;
					// (premultiplied with alpha 0 but some colour: light added, kept. KiriKiri's C
					// Photoshop-style blends, used on ARM, left such pixels before krkrz-psalpha.patch:
					// G-Senjou's speaker tint, omPsMultiplicative over a line layer's add-alpha text,
					// zeroed their alpha, and the add-alpha layer still showed them. Skipped, the text
					// vanished on the Shield)
					if (!a && !(r.premul && (c & 0xffffff))) continue;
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
	if (check && ovPartial)
	{
		// debug: drawn again whole, the overlay is the same
		ovCheck = OvBuf;
		PrevOv = cur;
		O = tTVPRect(0, 0, pw, ph);
		ovPartial = false;
		ovChecking = true;
		goto ovAgain;
	}
	if (ovChecking && ovCheck != OvBuf) fprintf(stderr, "(3DVN) hires BAD: partial overlay differs\n");
	Pf.Lap(Prof::Overlay);
	tTVPRect up = cur;
	if (!PrevOv.is_empty()) Unite(up, PrevOv);
	if (ovPartial && !TVPIntersectRect(&up, up, O)) up = tTVPRect(0, 0, 0, 0);
	if (!up.is_empty())
	{
		SDL_Rect r = { up.left, up.top, up.get_width(), up.get_height() };
		SDL_UpdateTexture(Overlay, &r, &OvBuf[(size_t)up.top * pw + up.left], pw * 4);
	}
	PrevOv = cur;
	Pf.Lap(Prof::UploadOv);
	lastOk = true;
	return true;
}

void TVP3dvnHiresDrawOverlay(SDL_Renderer *ren)
{
	const char *noov = getenv("KRKR_HIRES_NOOV");   // debug: the text-free picture alone
	if (GpuOn)
	{
		// G over the game's picture, the overlay over it
		if (!GTex || GpuU.is_empty()) return;
		SDL_Rect gr = { GpuU.left, GpuU.top, GpuU.get_width(), GpuU.get_height() };
		SDL_RenderCopy(ren, GTex, &gr, &gr);
		if (!OvT || (noov && *noov) || GpuOv.is_empty()) return;
		tjs_int lw = 0, lh = 0;
		int tw = 0, th = 0;
		SDL_RenderGetLogicalSize(ren, &lw, &lh);
		SDL_QueryTexture(OvT, nullptr, nullptr, &tw, &th);
		if (lw <= 0 || lh <= 0 || tw <= 0 || th <= 0) return;
		float kx = (float)lw / tw, ky = (float)lh / th;
		SDL_Rect sr = { GpuOv.left, GpuOv.top, GpuOv.get_width(), GpuOv.get_height() };
		SDL_FRect dr = { sr.x * kx, sr.y * ky, sr.w * kx, sr.h * ky };
		SDL_RenderCopyF(ren, OvT, &sr, &dr);
		return;
	}
	if (!Overlay || (noov && *noov) || PrevOv.is_empty()) return;
	// only the part with text (the rest is transparent), at the place the whole overlay maps it to
	tjs_int lw = 0, lh = 0;
	SDL_RenderGetLogicalSize(ren, &lw, &lh);
	if (lw <= 0 || lh <= 0) { SDL_RenderCopy(ren, Overlay, nullptr, nullptr); return; }
	float kx = (float)lw / OvW, ky = (float)lh / OvH;
	SDL_Rect sr = { PrevOv.left, PrevOv.top, PrevOv.get_width(), PrevOv.get_height() };
	SDL_FRect dr = { sr.x * kx, sr.y * ky, sr.w * kx, sr.h * ky };
	SDL_RenderCopyF(ren, Overlay, &sr, &dr);
}
