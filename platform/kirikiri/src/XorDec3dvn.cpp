// 3DVN: built-in stand-in for the small XP3 protection plugin of some KiriKiri 2 releases (G-Senjou
// no Maou on Steam: plugin/sys.tpm), so the game runs from its original, unmodified archives.
// (From the KiriKiri drop-in AppImage, krkr-dropin, which is derived from 3DVN: same author.)
//
// On Windows the .tpm is loaded before the game's startup.tjs and installs an XP3 extraction
// filter (TVPSetXP3ArchiveExtractionFilter). Its scheme: every byte of a file from offset 5 on
// is XORed with one byte of the file's Adler-32 checksum (the "adlr" of the archive's index,
// the checksum of the plain file), (hash >> 12) & 0xff.
//
// Nothing game-specific is built in: the filter is turned on only when it turns the game's own
// startup.tjs into the file its archive's checksum describes (and the plain file does not
// match). -xp3xor=no turns it off, -xp3xor=yes forces it on. A cxdec.tpm game (CxDec3dvn.cpp,
// checked first) keeps its filter. tools/xp3.py and source/xp3.c read the same archives.

#include "tjsCommHead.h"
#include "StorageIntf.h"
#include "XP3Archive.h"
#include "DebugIntf.h"
#include "SysInitIntf.h"
#include "ScriptMgnIntf.h"
#include "BinaryStream.h"
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <zlib.h>

extern tTVPXP3ArchiveExtractionFilter TVPXP3ArchiveExtractionFilter;   // XP3Archive.cpp

namespace {

bool Decrypt = true;        // false while probing the plain file
bool Seen = false;          // a file read through an XP3 archive since the last reset
tjs_uint32 SeenHash = 0;

void TVP_tTVPXP3ArchiveExtractionFilter_CONVENTION Filter(tTVPXP3ExtractionFilterInfo *info)
{
	Seen = true;
	SeenHash = info->FileHash;
	if (!Decrypt) return;
	const uint8_t key = (uint8_t)(info->FileHash >> 12);
	if (!key) return;
	uint8_t *p = (uint8_t *)info->Buffer;
	tjs_uint n = info->BufferSize;
	// the first 5 bytes of the file stay as they are
	tjs_uint skip = info->Offset >= 5 ? 0 : (tjs_uint)(5 - info->Offset);
	if (skip >= n) return;
	p += skip; n -= skip;
	// then byte by byte to a word boundary, a word at a time, the rest by bytes (the same
	// result; the byte loop was 6-8 instructions a byte on the Wii U's 32-bit CPU)
	while (n && ((uintptr_t)p & 3)) { *p++ ^= key; n--; }
	const uint32_t k4 = key * 0x01010101u;
	for (; n >= 4; n -= 4, p += 4) {   // (memcpy: aligned word loads / stores, no aliasing question)
		uint32_t v;
		memcpy(&v, p, 4);
		v ^= k4;
		memcpy(p, &v, 4);
	}
	while (n--) *p++ ^= key;
}

bool ReadAll(const ttstr &name, std::vector<uint8_t> &out)
{
	tTJSBinaryStream *s = nullptr;
	try {
		s = TVPCreateBinaryStreamForRead(name, TJS_W(""));
		uint64_t size = s->GetSize();
		if (size > 64 * 1024 * 1024) { delete s; return false; }
		out.resize((size_t)size);
		if (size) s->ReadBuffer(out.data(), (tjs_uint)size);
		delete s;
		return true;
	} catch (...) {
		delete s;
		return false;
	}
}

// read the file through the filter; true when its checksum is the archive's
bool Matches(const ttstr &name, bool decrypt)
{
	Decrypt = decrypt;
	Seen = false;
	std::vector<uint8_t> data;
	if (!ReadAll(name, data) || !Seen) return false;
	uLong a = adler32(0L, Z_NULL, 0);
	a = adler32(a, data.data(), (uInt)data.size());
	return (tjs_uint32)a == SeenHash;
}

} // namespace

// Called before the game's startup.tjs runs (as KiriKiri 2 loads the .tpm plugins first), from
// the prelude (Builtin3dvn.cpp), after CxDec3dvn's check: a filter already set is left alone.
void TVP3dvnXorDecInit()
{
	tTJSVariant opt;
	std::string option;
	if (TVPGetCommandLine(TJS_W("-xp3xor"), &opt)) option = ttstr(opt).AsNarrowStdString();
	if (option == "no" || TVPXP3ArchiveExtractionFilter) return;

	tTJSVariant v;
	TVPExecuteExpression(TJS_W("System.exePath"), &v);
	ttstr startup = TVPProjectDir + TJS_W("startup.tjs");
	if (!TVPIsExistentStorageNoSearch(startup)) startup = ttstr(v) + TJS_W("data.xp3>startup.tjs");

	TVPSetXP3ArchiveExtractionFilter(Filter);
	bool forced = option == "yes";
	if (!forced)
	{
		if (!Matches(startup, false))   // plain, or not in an archive with checksums
		{
			if (!Seen || !Matches(startup, true))
			{
				TVPSetXP3ArchiveExtractionFilter(nullptr);
				return;
			}
		}
		else
		{
			TVPSetXP3ArchiveExtractionFilter(nullptr);
			return;
		}
	}
	Decrypt = true;
	TVPAddImportantLog(ttstr(TJS_W("(3DVN) XP3 archives: built-in checksum-XOR decryption (sys.tpm stand-in)")) +
		(forced ? TJS_W(", forced by -xp3xor=yes") : TJS_W("")));
}
