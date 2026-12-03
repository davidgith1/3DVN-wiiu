// 3DVN: built-in stand-in for KiriKiri 2's "cxdec.tpm" protection plugin (CxEncryption, "TVPCx"),
// so games whose XP3 archives it protects run from their original, unmodified files.
//
// On Windows the game's cxdec.tpm is loaded automatically (a *.tpm next to the .exe) and installs an
// XP3 extraction filter (TVPSetXP3ArchiveExtractionFilter) that decrypts every archive read. Its key
// schedule is a small x86 routine generated from the file's hash, drawing constants from a 4 KB
// "Encryption control block" inside the .tpm. Here the same routine runs as a tiny interpreter:
//
//  - the control block is read at run time from the game's own .tpm (in the game folder, found by
//    its " Encryption control block" text): nothing of the game is part of this program;
//  - the per-game numbers (mask, offset and the order of the generator's branches) are given with
//    -cxdec=MASK,OFFSET[,PROLOG,ODD,EVEN] (e.g. -cxdec=0x143,0x787,012,012345,01234567), or taken
//    from the small table below, checked against the game's startup.tjs;
//  - -cxdec=no turns it off.
//
// The algorithm follows GARbro's ArcFormats/KiriKiri/KiriKiriCx.cs (MIT licence, (C) 2014-2016
// morkt, https://github.com/morkt/GARbro), which documents it; the table's numbers are the ones
// GARbro publishes in its scheme database (ArcFormats/Resources/Formats.dat).

#include "tjsCommHead.h"
#include "StorageIntf.h"
#include "XP3Archive.h"
#include "DebugIntf.h"
#include "ScriptMgnIntf.h"
#include "SysInitIntf.h"
#include "BinaryStream.h"
#include "CharacterSet.h"
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <dirent.h>

namespace {

struct CxParams
{
	const char *game;
	uint32_t mask, offset;
	uint8_t prolog[3], odd[6], even[8];
};

// Per-game numbers, from GARbro's scheme database (see above).
const CxParams CxKnown[] = {
	{ "Fate/hollow ataraxia", 0x143, 0x787, {0, 1, 2}, {0, 1, 2, 3, 4, 5}, {0, 1, 2, 3, 4, 5, 6, 7} },
};

enum Op : uint32_t
{
	RET, LOAD_ARG, PUSH_EBX, POP_EBX, PUSH_ECX, POP_ECX, MOV_EBX_EAX, MOV_EAX_EDI, MOV_ECX_EBX,
	AND_ECX_0F, SHR_EBX_1, SHL_EAX_1, SHR_EAX_CL, SHL_EAX_CL, OR_EAX_EBX, NOT_EAX, NEG_EAX,
	DEC_EAX, INC_EAX, ADD_EAX_EBX, SUB_EAX_EBX, IMUL_EAX_EBX, TABLE,
	// followed by an immediate
	MOV_EAX_IMM, AND_EBX_IMM, AND_EAX_IMM, XOR_EAX_IMM, ADD_EAX_IMM, SUB_EAX_IMM,
};

// One generated key routine. "length" counts the x86 bytes the original would take: it must
// stay within 128, or generation starts again one stage smaller (as the plugin does).
struct Program
{
	std::vector<uint32_t> code;
	int length = 0;
	uint32_t seed = 0;

	uint32_t Random()
	{
		uint32_t s = seed;
		seed = 1103515245u * s + 12345u;
		return seed ^ (s << 16) ^ (s >> 16);
	}
	bool Nop(int n) { if (length + n > 128) return false; length += n; return true; }
	bool Emit(uint32_t op, int n = 1) { if (length + n > 128) return false; length += n; code.push_back(op); return true; }
	bool Imm(uint32_t v) { if (length + 4 > 128) return false; length += 4; code.push_back(v); return true; }
};

class CxDecoder
{
public:
	CxParams params;
	uint32_t block[1024];   // the control block's dwords as they are in the .tpm
	std::vector<uint32_t> programs[128];

	void Build()
	{
		for (uint32_t seed = 0; seed < 128; seed++)
		{
			Program p;
			p.seed = seed;
			for (int stage = 5; stage > 0; stage--)
			{
				p.code.clear();
				p.length = 0;   // the random sequence carries on, as in the plugin
				if (p.Nop(5) && p.Emit(LOAD_ARG, 4) && Body(p, stage) && p.Nop(5) && p.Emit(RET)) break;
			}
			programs[seed] = p.code;
		}
	}

	uint32_t Run(uint32_t seed, uint32_t arg) const
	{
		const std::vector<uint32_t> &c = programs[seed];
		uint32_t eax = 0, ebx = 0, ecx = 0, edi = 0;
		uint32_t stack[64];
		int sp = 0;
		for (size_t i = 0; i < c.size(); i++)
		{
			uint32_t imm = 0;
			uint32_t op = c[i];
			if (op >= MOV_EAX_IMM) imm = c[++i];
			switch (op)
			{
			case RET: return eax;
			case LOAD_ARG: edi = arg; break;
			case PUSH_EBX: if (sp < 64) stack[sp++] = ebx; break;
			case POP_EBX: if (sp > 0) ebx = stack[--sp]; break;
			case PUSH_ECX: if (sp < 64) stack[sp++] = ecx; break;
			case POP_ECX: if (sp > 0) ecx = stack[--sp]; break;
			case MOV_EBX_EAX: ebx = eax; break;
			case MOV_EAX_EDI: eax = edi; break;
			case MOV_ECX_EBX: ecx = ebx; break;
			case AND_ECX_0F: ecx &= 0x0f; break;
			case SHR_EBX_1: ebx >>= 1; break;
			case SHL_EAX_1: eax <<= 1; break;
			case SHR_EAX_CL: eax >>= ecx; break;
			case SHL_EAX_CL: eax <<= ecx; break;
			case OR_EAX_EBX: eax |= ebx; break;
			case NOT_EAX: eax = ~eax; break;
			case NEG_EAX: eax = 0u - eax; break;
			case DEC_EAX: eax--; break;
			case INC_EAX: eax++; break;
			case ADD_EAX_EBX: eax += ebx; break;
			case SUB_EAX_EBX: eax -= ebx; break;
			case IMUL_EAX_EBX: eax *= ebx; break;
			case TABLE: eax = block[eax & 0x3ff]; break;
			case MOV_EAX_IMM: eax = imm; break;
			case AND_EBX_IMM: ebx &= imm; break;
			case AND_EAX_IMM: eax &= imm; break;
			case XOR_EAX_IMM: eax ^= imm; break;
			case ADD_EAX_IMM: eax += imm; break;
			case SUB_EAX_IMM: eax -= imm; break;
			}
		}
		return eax;
	}

	void Decode(uint32_t key, uint64_t offset, uint8_t *buf, uint32_t count) const
	{
		uint32_t seed = key & 0x7f;
		uint32_t arg = key >> 7;
		uint32_t r1 = Run(seed, arg), r2 = Run(seed, ~arg);
		uint64_t key1 = r2 >> 16, key2 = r2 & 0xffff;
		uint8_t key3 = (uint8_t)r1;
		if (key1 == key2) key2++;
		if (key3 == 0) key3 = 1;
		if (key2 >= offset && key2 < offset + count) buf[key2 - offset] ^= (uint8_t)(r1 >> 16);
		if (key1 >= offset && key1 < offset + count) buf[key1 - offset] ^= (uint8_t)(r1 >> 8);
		for (uint32_t i = 0; i < count; i++) buf[i] ^= key3;
	}

	void Decrypt(uint32_t hash, uint64_t offset, uint8_t *buf, uint32_t count) const
	{
		uint64_t base = (uint64_t)(hash & params.mask) + params.offset;
		if (offset < base)
		{
			uint32_t n = (uint32_t)std::min<uint64_t>(base - offset, count);
			Decode(hash, offset, buf, n);
			offset += n;
			buf += n;
			count -= n;
		}
		if (count) Decode((hash >> 16) ^ hash, offset, buf, count);
	}

private:
	bool Body(Program &p, int stage)
	{
		if (stage == 1) return Prolog(p);
		if (!p.Emit(PUSH_EBX)) return false;
		if ((p.Random() & 1) ? !Body(p, stage - 1) : !Body2(p, stage - 1)) return false;
		if (!p.Emit(MOV_EBX_EAX, 2)) return false;
		if ((p.Random() & 1) ? !Body(p, stage - 1) : !Body2(p, stage - 1)) return false;
		return Odd(p) && p.Emit(POP_EBX);
	}
	bool Body2(Program &p, int stage)
	{
		if (stage == 1) return Prolog(p);
		bool rc = (p.Random() & 1) ? Body(p, stage - 1) : Body2(p, stage - 1);
		return rc && Even(p);
	}
	bool Prolog(Program &p)
	{
		switch (params.prolog[p.Random() % 3])
		{
		case 2:   // MOV ESI, block; MOV EAX, imm & 0x3ff; MOV EAX, [ESI+EAX*4]
			return p.Nop(5) && p.Emit(MOV_EAX_IMM, 2) && p.Imm(p.Random() & 0x3ff) && p.Emit(TABLE, 0);
		case 1: return p.Emit(MOV_EAX_EDI, 2);
		default: return p.Emit(MOV_EAX_IMM) && p.Imm(p.Random());
		}
	}
	bool Even(Program &p)
	{
		switch (params.even[p.Random() & 7])
		{
		case 0: return p.Emit(NOT_EAX, 2);
		case 1: return p.Emit(DEC_EAX);
		case 2: return p.Emit(NEG_EAX, 2);
		case 3: return p.Emit(INC_EAX);
		case 4: return p.Nop(5) && p.Emit(AND_EAX_IMM) && p.Imm(0x3ff) && p.Emit(TABLE, 3);
		case 5:
			return p.Emit(PUSH_EBX) && p.Emit(MOV_EBX_EAX, 2) && p.Emit(AND_EBX_IMM, 2) && p.Imm(0xaaaaaaaa)
				&& p.Emit(AND_EAX_IMM) && p.Imm(0x55555555) && p.Emit(SHR_EBX_1, 2) && p.Emit(SHL_EAX_1, 2)
				&& p.Emit(OR_EAX_EBX, 2) && p.Emit(POP_EBX);
		case 6: return p.Emit(XOR_EAX_IMM) && p.Imm(p.Random());
		default:
			{
				bool rc = (p.Random() & 1) ? p.Emit(ADD_EAX_IMM) : p.Emit(SUB_EAX_IMM);
				return rc && p.Imm(p.Random());
			}
		}
	}
	bool Odd(Program &p)
	{
		switch (params.odd[p.Random() % 6])
		{
		case 0: return p.Emit(PUSH_ECX) && p.Emit(MOV_ECX_EBX, 2) && p.Emit(AND_ECX_0F, 3) && p.Emit(SHR_EAX_CL, 2) && p.Emit(POP_ECX);
		case 1: return p.Emit(PUSH_ECX) && p.Emit(MOV_ECX_EBX, 2) && p.Emit(AND_ECX_0F, 3) && p.Emit(SHL_EAX_CL, 2) && p.Emit(POP_ECX);
		case 2: return p.Emit(ADD_EAX_EBX, 2);
		case 3: return p.Emit(NEG_EAX, 2) && p.Emit(ADD_EAX_EBX, 2);
		case 4: return p.Emit(IMUL_EAX_EBX, 3);
		default: return p.Emit(SUB_EAX_EBX, 2);
		}
	}
};

CxDecoder *Active = nullptr;   // the filter in use (built once, then only read: any thread)

void TVP_tTVPXP3ArchiveExtractionFilter_CONVENTION Filter(tTVPXP3ExtractionFilterInfo *info)
{
	if (Active && info->SizeOfSelf == sizeof(tTVPXP3ExtractionFilterInfo))
		Active->Decrypt(info->FileHash, info->Offset, (uint8_t *)info->Buffer, info->BufferSize);
}

bool ReadAll(const ttstr &name, std::vector<uint8_t> &out, size_t limit)
{
	tTJSBinaryStream *s = nullptr;
	try {
		s = TVPCreateBinaryStreamForRead(name, TJS_W(""));
		uint64_t size = s->GetSize();
		if (size > limit) size = limit;
		out.resize((size_t)size);
		if (size) s->ReadBuffer(out.data(), (tjs_uint)size);
		delete s;
		return true;
	} catch (...) {
		delete s;
		return false;
	}
}

// The files in a folder of the local file system (given as a storage name)
bool ListFolder(const ttstr &storage, std::vector<ttstr> &list)
{
	ttstr local = storage;
	std::string path;
	try { TVPGetLocalName(local); } catch (...) { return false; }
	if (local.IsEmpty() || !TVPUtf16ToUtf8(path, local.AsStdString())) return false;
	DIR *d = opendir(path.c_str());
	if (!d) return false;
	while (struct dirent *e = readdir(d)) if (e->d_name[0] != '.') list.push_back(ttstr(e->d_name));
	closedir(d);
	return true;
}

// The control block from a .tpm: 4096 bytes at a dword boundary starting with its text
bool FindBlock(const std::vector<uint8_t> &tpm, uint32_t *block)
{
	static const char sig[] = " Encryption control block";
	size_t n = sizeof(sig) - 1;
	if (tpm.size() < 0x1000) return false;
	for (size_t at = 0; at + 0x1000 <= tpm.size(); at += 4)
	{
		if (tpm[at] == ' ' && !memcmp(&tpm[at], sig, n))
		{
			// the .tpm's little-endian dwords, in the CPU's order (the Wii U: big-endian)
			for (size_t i = 0; i < 1024; i++)
			{
				const uint8_t *d = &tpm[at + i * 4];
				block[i] = (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
			}
			return true;
		}
	}
	return false;
}

// Does a decrypted startup.tjs look like one? Text (Shift-JIS / UTF-8) without control
// characters that names a script call, UTF-16 with its BOM, or compiled TJS2.
bool LooksLikeStartup(const std::vector<uint8_t> &d)
{
	if (d.size() >= 2 && d[0] == 0xff && d[1] == 0xfe)
	{
		for (size_t i = 3; i < d.size() && i < 512; i += 2) if (d[i] != 0 && d[i] > 0x9f && d[i] < 0xe0) return false;
		return true;
	}
	if (d.size() >= 4 && !memcmp(d.data(), "TJS2", 4)) return true;
	for (uint8_t c : d) if (c < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != 0x1a) return false;
	std::string s(d.begin(), d.end());
	return s.find("Scripts") != std::string::npos || s.find("Storages") != std::string::npos
		|| s.find("Plugins") != std::string::npos || s.find(".tjs") != std::string::npos;
}

bool ParseDigits(const std::string &s, uint8_t *out, size_t n)
{
	if (s.size() != n) return false;
	for (size_t i = 0; i < n; i++)
	{
		if (s[i] < '0' || s[i] >= (char)('0' + n)) return false;
		out[i] = (uint8_t)(s[i] - '0');
	}
	return true;
}

// -cxdec=MASK,OFFSET[,PROLOG,ODD,EVEN]
bool ParseOption(const std::string &v, CxParams &p)
{
	std::vector<std::string> part;
	size_t start = 0;
	for (;;)
	{
		size_t comma = v.find(',', start);
		part.push_back(v.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
		if (comma == std::string::npos) break;
		start = comma + 1;
	}
	if (part.size() != 2 && part.size() != 5) return false;
	char *end;
	p.mask = (uint32_t)strtoul(part[0].c_str(), &end, 0);
	if (*end) return false;
	p.offset = (uint32_t)strtoul(part[1].c_str(), &end, 0);
	if (*end) return false;
	static const CxParams plain = { "", 0, 0, {0, 1, 2}, {0, 1, 2, 3, 4, 5}, {0, 1, 2, 3, 4, 5, 6, 7} };
	memcpy(p.prolog, plain.prolog, 3);
	memcpy(p.odd, plain.odd, 6);
	memcpy(p.even, plain.even, 8);
	if (part.size() == 5)
		return ParseDigits(part[2], p.prolog, 3) && ParseDigits(part[3], p.odd, 6) && ParseDigits(part[4], p.even, 8);
	return true;
}

} // namespace

// Called before the game's startup.tjs runs (TVP3dvnRunPrelude), as KiriKiri 2 loads the .tpm
// plugins next to its .exe before it.
void TVP3dvnCxdecInit()
{
	tTJSVariant opt;
	std::string option;
	if (TVPGetCommandLine(TJS_W("-cxdec"), &opt)) option = ttstr(opt).AsNarrowStdString();
	if (option == "no") return;

	tTJSVariant v;
	TVPExecuteExpression(TJS_W("System.exePath"), &v);
	ttstr folder = v;

	// the .tpm with a control block: the game's folder, then its plugin/ and system/ folders
	static CxDecoder decoder;
	ttstr tpmname;
	const tjs_char *const subs[] = { TJS_W(""), TJS_W("plugin/"), TJS_W("system/") };
	for (const tjs_char *sub : subs)
	{
		std::vector<ttstr> list;
		if (!ListFolder(folder + sub, list)) continue;
		for (const ttstr &name : list)
		{
			ttstr lower = name.AsLowerCase();
			if (lower.GetLen() < 5 || ttstr(lower.c_str() + lower.GetLen() - 4) != TJS_W(".tpm")) continue;
			std::vector<uint8_t> tpm;
			if (ReadAll(folder + sub + name, tpm, 16 * 1024 * 1024) && FindBlock(tpm, decoder.block))
			{
				tpmname = folder + sub + name;
				break;
			}
		}
		if (!tpmname.IsEmpty()) break;
	}
	if (tpmname.IsEmpty())
	{
		if (!option.empty()) TVPAddImportantLog(TJS_W("(3DVN) cxdec: -cxdec given, but no .tpm with a control block in the game folder"));
		return;
	}

	// the numbers: given, or a known set that decrypts the game's startup.tjs
	ttstr startup = TVPProjectDir + TJS_W("startup.tjs");
	if (!TVPIsExistentStorageNoSearch(startup)) startup = folder + TJS_W("data.xp3>startup.tjs");
	std::vector<CxParams> candidates;
	if (!option.empty())
	{
		CxParams p;
		if (!ParseOption(option, p))
		{
			TVPAddImportantLog(TJS_W("(3DVN) cxdec: cannot read -cxdec=") + ttstr(option.c_str()) +
				TJS_W(" (MASK,OFFSET[,PROLOG,ODD,EVEN], e.g. 0x143,0x787,012,012345,01234567)"));
			return;
		}
		p.game = "-cxdec";
		candidates.push_back(p);
	}
	else
	{
		for (const CxParams &p : CxKnown) candidates.push_back(p);
	}
	for (const CxParams &p : candidates)
	{
		decoder.params = p;
		decoder.Build();
		Active = &decoder;
		TVPSetXP3ArchiveExtractionFilter(Filter);
		std::vector<uint8_t> text;
		bool ok = ReadAll(startup, text, 4096) && LooksLikeStartup(text);
		if (ok || !option.empty())
		{
			// the plugin's disc check (the game's title.ks asks it before the title screen): the
			// archives are read as they are, from the user's own copy
			TVPExecuteScript(ttstr(TJS_W("if(typeof global.CheckDisc == 'undefined') global.CheckDisc = function() { return 'useful'; };\n")
				TJS_W("if(typeof global.PreCheckDisc == 'undefined') global.PreCheckDisc = function() { return 'useful'; };\n")),
				ttstr(TJS_W("cxdec (3DVN)")), 0);
			TVPAddImportantLog(TJS_W("(3DVN) cxdec: ") + tpmname + TJS_W(": built-in CxDec decryption (") +
				ttstr(p.game) + (ok ? TJS_W(")") : TJS_W("; startup.tjs does not look decrypted)")));
			return;
		}
		TVPSetXP3ArchiveExtractionFilter(nullptr);
		Active = nullptr;
	}
	TVPAddImportantLog(TJS_W("(3DVN) cxdec: ") + tpmname + TJS_W(" protects this game, but its numbers are not known: ")
		TJS_W("give them with -cxdec=MASK,OFFSET,PROLOG,ODD,EVEN (GARbro's scheme database lists them)"));
}
