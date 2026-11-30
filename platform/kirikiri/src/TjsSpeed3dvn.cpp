//---------------------------------------------------------------------------
// 3DVN: TJS speed-ups that keep scripts' behaviour exactly as it was (see
// platform/kirikiri/README.md, "Script speed"). Hooked into Kirikiri Z's TJS2 by
// patches/krkrz-tjsspeed.patch.
//
// 1. Word wrapping (Nagato's English word wrap, used by fan translations of KiriKiri games,
//    G-Senjou no Maou's among them): its `ch` handler rebuilds the scenario line without its
//    [tags] for every character shown, reading conductor.curLineStr[i] character by character
//    in TJS (a 600-character line: ~6,000 property reads and string operations per character,
//    most of a click's time while text types). The loop is recognised in the script's text
//    when it is compiled (the exact statements, whitespace and comments aside) and compiled as
//    one call of a native function doing the same: the same result, same variables, same
//    source positions (the replacement keeps every line break where it was).
//
// 2. Compiled scripts kept between runs: a script's compiled form (its contexts' code, data,
//    source positions, and the members compiling registered) is kept in a cache file the
//    first time the script is compiled; next time the same text (compared in full) is
//    loaded from there instead of compiled. Kept: statements (Scripts.exec / execStorage,
//    KAG's [iscript]), not expressions; not scripts using the preprocessor (@set / @if);
//    keyed by the text, the compile options and the engine build (its file's size and time).
//    Constant arrays and dictionaries ((const) [...], (const) %[...]) are rebuilt as compiling
//    builds them: elements added / members set in the same order.
//    KRKR_TJSCACHE=0 turns it off, KRKR_TJSCACHE=DIR keeps the file in DIR (default: the
//    app's cache folder on Android, $XDG_CACHE_HOME/krkrsdl2-3dvn or ~/.cache/... on PC).
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#include "tjs.h"
#include "tjsNative.h"
#include "tjsScriptBlock.h"
#include "tjsInterCodeGen.h"
#include "tjsGlobalStringMap.h"
#include "DebugIntf.h"
#include "SysInitIntf.h"
#include "CharacterSet.h"
#include "tjsArray.h"
#include "tjsDictionary.h"
#include <SDL.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include <string>
#include <map>
#include <set>
#include <unordered_map>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <dlfcn.h>
#include <link.h>
#include <elf.h>
#include <errno.h>

namespace TJS
{

//---------------------------------------------------------------------------
// 1. the word-wrapping loop
//---------------------------------------------------------------------------
// the loop as the translations' MainWindow.tjs has it (comments and layout do not matter)
static const tjs_char TJS3dvnWrapLoop[] = TJS_W(
	"for(var i=0,depth=0; i<conductor.curLineStr.length; i++)"
	"{"
	"	if(conductor.curLineStr[i]!='[')"
	"	{"
	"		if(conductor.curLineStr[i]!='\\\\')"
	"		cleanStr += conductor.curLineStr[i];"
	"	}"
	"	else"
	"	{"
	"		for(var depth=0; i<conductor.curLineStr.length; i++)"
	"		{"
	"			if(conductor.curLineStr[i]=='[')"
	"			{"
	"				depth++;"
	"			}"
	"			else if(conductor.curLineStr[i]==']')"
	"			{"
	"				depth--;"
	"				if(depth<=0)"
	"					break;"
	"			}"
	"		}"
	"	}"
	"}");
// what it is compiled as instead (same variables: cleanStr and conductor as the loop sees them)
static const tjs_char TJS3dvnWrapCall[] =
	TJS_W("cleanStr = krkr3dvnWrapClean(conductor.curLineStr, cleanStr);");

static inline bool TJS3dvnIdentChar(tjs_char c)
{
	return (c >= TJS_W('a') && c <= TJS_W('z')) || (c >= TJS_W('A') && c <= TJS_W('Z')) ||
		(c >= TJS_W('0') && c <= TJS_W('9')) || c == TJS_W('_') || c == TJS_W('$') || c >= 0x80;
}

// Reads script text as a stream of significant characters: comments dropped, whitespace
// dropped except one space between two identifier characters ("var i", "else if"), string
// literals as they are.
class tTJS3dvnNormReader
{
	const tjs_char *P;
	tjs_char Last = 0;     // last character given
	int InString = 0;      // the quote while in a string literal
	bool Escape = false;
	bool Space = false;    // whitespace (or a comment) since the last character
	tjs_char Pending = 0;  // a character read ahead after a space
public:
	tTJS3dvnNormReader(const tjs_char *p) : P(p) {}
	const tjs_char *Pos() const { return P; }
	// the next significant character, 0 at the end of the text
	tjs_char Next()
	{
		if(Pending) { tjs_char c = Pending; Pending = 0; return Last = c; }
		for(;;)
		{
			tjs_char c = *P;
			if(!c) return 0;
			if(InString)
			{
				P++;
				if(Escape) Escape = false;
				else if(c == TJS_W('\\')) Escape = true;
				else if(c == InString) InString = 0;
				return Last = c;
			}
			if(c == TJS_W(' ') || c == TJS_W('\t') || c == TJS_W('\r') || c == TJS_W('\n'))
			{
				P++; Space = true; continue;
			}
			if(c == TJS_W('/') && P[1] == TJS_W('/'))
			{
				while(*P && *P != TJS_W('\r') && *P != TJS_W('\n')) P++;
				Space = true; continue;
			}
			if(c == TJS_W('/') && P[1] == TJS_W('*'))
			{
				P += 2;
				while(*P && !(P[0] == TJS_W('*') && P[1] == TJS_W('/'))) P++;
				if(*P) P += 2;
				Space = true; continue;
			}
			P++;
			if(c == TJS_W('\'') || c == TJS_W('"')) InString = c;
			if(Space && TJS3dvnIdentChar(Last) && TJS3dvnIdentChar(c))
			{
				Space = false;
				Pending = c;
				return Last = TJS_W(' ');
			}
			Space = false;
			return Last = c;
		}
	}
};

static std::vector<tjs_char> TJS3dvnNormalize(const tjs_char *s)
{
	std::vector<tjs_char> out;
	tTJS3dvnNormReader r(s);
	for(tjs_char c; (c = r.Next()) != 0;) out.push_back(c);
	return out;
}

// If 'text' contains the loop at 'p' (a "for" not inside a word), the end of it, else NULL
static const tjs_char * TJS3dvnMatchWrapLoop(const tjs_char *p, const std::vector<tjs_char> &needle)
{
	tTJS3dvnNormReader r(p);
	for(size_t i = 0; i < needle.size(); i++)
		if(r.Next() != needle[i]) return NULL;
	return r.Pos();
}

// krkr3dvnWrapClean(line, init): what the loop leaves in cleanStr, given the line it reads
// (conductor.curLineStr) and cleanStr before it. The loop appends each character of the line
// that is not '\\' and not inside [...] (nested brackets counted; a ']' that brings the depth
// to 0 or below ends the tag) with cleanStr += c: init += (those characters), and init itself
// when there are none.
class tTJS3dvnWrapCleanFunction : public tTJSNativeFunction
{
protected:
	tjs_error Process(tTJSVariant *result, tjs_int numparams, tTJSVariant **param,
		iTJSDispatch2 *objthis)
	{
		if(numparams < 2) return TJS_E_BADPARAMCOUNT;
		if(param[0]->Type() != tvtString) return TJS_E_INVALIDPARAM;   // (KAGParser gives a string)
		const tTJSVariantString *vs = param[0]->AsStringNoAddRef();
		tjs_int len = vs ? vs->GetLength() : 0;
		const tjs_char *s = vs ? (const tjs_char *)*vs : NULL;
		std::vector<tjs_char> out;
		out.reserve(len + 1);
		for(tjs_int i = 0; i < len; i++)
		{
			if(s[i] != TJS_W('['))
			{
				if(s[i] != TJS_W('\\')) out.push_back(s[i]);
			}
			else
			{
				for(tjs_int depth = 0; i < len; i++)
				{
					if(s[i] == TJS_W('[')) depth++;
					else if(s[i] == TJS_W(']'))
					{
						depth--;
						if(depth <= 0) break;
					}
				}
			}
		}
		if(!result) return TJS_S_OK;
		*result = *param[1];
		if(!out.empty())
		{
			out.push_back(0);
			*result += tTJSVariant(&out[0]);
		}
		return TJS_S_OK;
	}
};

static tTJS *TJS3dvnHelpersOwner = NULL;

static void TJS3dvnRegisterHelpers(tTJS *owner)
{
	if(TJS3dvnHelpersOwner == owner) return;
	TJS3dvnHelpersOwner = owner;
	iTJSDispatch2 *global = owner->GetGlobalNoAddRef();
	iTJSDispatch2 *f = new tTJS3dvnWrapCleanFunction();
	tTJSVariant val(f, (iTJSDispatch2 *)NULL);
	f->Release();
	global->PropSet(TJS_MEMBERENSURE, TJS_W("krkr3dvnWrapClean"), NULL, &val, global);
}

// The script text to compile in place of 'text' (new[]), or NULL to compile it as it is.
// The replacement has the same length and its line breaks at the same places.
static tjs_char * TJS3dvnRewriteScript(tTJS *owner, const tjs_char *text)
{
	if(!text || !TJS_strstr(text, TJS_W("curLineStr"))) return NULL;
	static std::vector<tjs_char> needle;
	if(needle.empty()) needle = TJS3dvnNormalize(TJS3dvnWrapLoop);
	tjs_char *out = NULL;
	size_t textlen = TJS_strlen(text);
	// only where code is: outside comments, string literals and regular expressions (a '/'
	// after one of "(,=:[!&|?{};" or at the start begins one, as in the lexer's grammar)
	tjs_char last = 0;   // last significant code character
	for(const tjs_char *p = text; *p; )
	{
		tjs_char c = *p;
		if(c == TJS_W('/') && p[1] == TJS_W('/'))
		{
			while(*p && *p != TJS_W('\r') && *p != TJS_W('\n')) p++;
			continue;
		}
		if(c == TJS_W('/') && p[1] == TJS_W('*'))
		{
			p += 2;
			while(*p && !(p[0] == TJS_W('*') && p[1] == TJS_W('/'))) p++;
			if(*p) p += 2;
			continue;
		}
		if(c == TJS_W('\'') || c == TJS_W('"') ||
			(c == TJS_W('/') && (!last || TJS_strchr(TJS_W("(,=:[!&|?{};"), last))))
		{
			for(p++; *p && *p != c; p++)
				if(*p == TJS_W('\\') && p[1]) p++;
			if(*p) p++;
			last = c;
			continue;
		}
		if(c == TJS_W(' ') || c == TJS_W('\t') || c == TJS_W('\r') || c == TJS_W('\n')) { p++; continue; }
		if(c == TJS_W('f') && p[1] == TJS_W('o') && p[2] == TJS_W('r') &&
			!(p > text && TJS3dvnIdentChar(p[-1])))
		{
			const tjs_char *end = TJS3dvnMatchWrapLoop(p, needle);
			// the call goes on the loop's first line; the rest becomes spaces, line breaks kept
			size_t calllen = TJS_strlen(TJS3dvnWrapCall);
			const tjs_char *eol = p;
			while(end && eol < end && *eol != TJS_W('\r') && *eol != TJS_W('\n')) eol++;
			if(end && (size_t)(eol - p) >= calllen)
			{
				if(!out)
				{
					out = new tjs_char[textlen + 1];
					memcpy(out, text, (textlen + 1) * sizeof(tjs_char));
				}
				tjs_char *o = out + (p - text);
				for(const tjs_char *q = p; q < end; q++, o++)
					*o = (*q == TJS_W('\r') || *q == TJS_W('\n')) ? *q : TJS_W(' ');
				memcpy(out + (p - text), TJS3dvnWrapCall, calllen * sizeof(tjs_char));
				p = end;
				last = TJS_W('}');
				continue;
			}
		}
		last = c;
		p++;
	}
	if(out)
	{
		TJS3dvnRegisterHelpers(owner);
		TVPAddLog(TJS_W("(3DVN) word wrapping loop compiled as a native call"));
	}
	return out;
}


//---------------------------------------------------------------------------
// 2. compiled scripts kept between runs
//---------------------------------------------------------------------------
tTJS3dvnCompileRecorder *TJS3dvnRecorder = NULL;

static const char TJS3dvnCacheMagic[8] = { 'K', '3', 'T', 'J', 'S', 'C', '0', '1' };
static const tjs_uint32 TJS3dvnRecordMagic = 0x31434552;   // "REC1"
static const size_t TJS3dvnCacheMaxFile = 64 << 20;         // start over beyond this
static const size_t TJS3dvnCacheMinText = 32;               // shorter scripts: compiled

static inline tjs_uint64 TJS3dvnMix(tjs_uint64 h, tjs_uint64 v)
{
	h ^= v;
	h *= 0x9E3779B97F4A7C15ULL;
	return h ^ (h >> 29);
}
static tjs_uint64 TJS3dvnHashBytes(const void *p, size_t n, tjs_uint64 h = 0xCBF29CE484222325ULL)
{
	const unsigned char *b = (const unsigned char *)p;
	h = TJS3dvnMix(h, n);
	for(; n >= 8; n -= 8, b += 8)
	{
		tjs_uint64 v;
		memcpy(&v, b, 8);
		h = TJS3dvnMix(h, v);
	}
	tjs_uint64 v = 0;
	memcpy(&v, b, n);
	return TJS3dvnMix(h, v);
}

// writing and reading the cache's records
class tTJS3dvnWriter
{
public:
	std::vector<unsigned char> B;
	void Bytes(const void *p, size_t n) { B.insert(B.end(), (const unsigned char *)p, (const unsigned char *)p + n); }
	void U8(tjs_uint8 v) { B.push_back(v); }
	void U32(tjs_uint32 v) { Bytes(&v, 4); }
	void I32(tjs_int32 v) { Bytes(&v, 4); }
	void U64(tjs_uint64 v) { Bytes(&v, 8); }
	void Str(const tjs_char *s)   // NULL kept apart from ""
	{
		if(!s) { U32(0xFFFFFFFF); return; }
		tjs_uint32 n = (tjs_uint32)TJS_strlen(s);
		U32(n);
		Bytes(s, n * sizeof(tjs_char));
	}
};
class tTJS3dvnReader
{
	const unsigned char *P, *E;
public:
	bool Bad = false;
	tTJS3dvnReader(const unsigned char *p, size_t n) : P(p), E(p + n) {}
	bool Need(size_t n) { if((size_t)(E - P) < n) Bad = true; return !Bad; }
	const unsigned char *Bytes(size_t n) { if(!Need(n)) return NULL; const unsigned char *r = P; P += n; return r; }
	tjs_uint8 U8() { const unsigned char *b = Bytes(1); return b ? *b : 0; }
	tjs_uint32 U32() { tjs_uint32 v = 0; const unsigned char *b = Bytes(4); if(b) memcpy(&v, b, 4); return v; }
	tjs_int32 I32() { return (tjs_int32)U32(); }
	tjs_uint64 U64() { tjs_uint64 v = 0; const unsigned char *b = Bytes(8); if(b) memcpy(&v, b, 8); return v; }
	// a string: false for NULL
	bool Str(std::vector<tjs_char> &out)
	{
		tjs_uint32 n = U32();
		out.clear();
		if(n == 0xFFFFFFFF) return false;
		if(n > (1u << 28)) { Bad = true; return false; }
		const unsigned char *b = Bytes((size_t)n * sizeof(tjs_char));
		if(!b) return false;
		out.resize(n + 1);
		memcpy(&out[0], b, n * sizeof(tjs_char));
		out[n] = 0;
		return true;
	}
	bool AtEnd() const { return P == E; }
};

// a value in a context's data area
enum
{
	tvkVoid, tvkInteger, tvkReal, tvkStringNull, tvkString, tvkOctetNull, tvkOctet,
	tvkObjectNull, tvkContext, tvkConstArray, tvkConstDictionary
};

class tTJS3dvnCompileCache : public tTJS3dvnCompileRecorder
{
public:
	// what compiling did, noted while it runs
	// members registered: parent, child (NULL once freed: replaced by a later one of its name)
	struct tReg { tTJSInterCodeContext *Parent, *Child; ttstr Name; };
	std::vector<tReg> Registrations;
	std::map<iTJSDispatch2 *, std::vector<ttstr> > DictOrder;
	void Registered(tTJSInterCodeContext *parent, tTJSInterCodeContext *child)
		{ Registrations.push_back(tReg{ parent, child, ttstr(child->Name) }); }
	void DictElement(iTJSDispatch2 *dict, const tjs_char *name)
		{ DictOrder[dict].push_back(ttstr(name)); }
	void Removed(tTJSInterCodeContext *cntx)
	{
		for(tReg &r : Registrations)
		{
			if(r.Parent == cntx) r.Parent = NULL;
			if(r.Child == cntx) r.Child = NULL;
		}
	}

	//-----------------------------------------------------------------------
	// saving a block just compiled (false: it cannot be kept)
	std::map<const iTJSDispatch2 *, tjs_int> Index;
	std::set<iTJSDispatch2 *> Seen;
	const tjs_char *Why = TJS_W("a value it cannot keep");

	bool PutValue(tTJS3dvnWriter &w, const tTJSVariant &v)
	{
		switch(v.Type())
		{
		case tvtVoid: w.U8(tvkVoid); return true;
		case tvtInteger: w.U8(tvkInteger); w.U64((tjs_uint64)(tTVInteger)v.AsInteger()); return true;
		case tvtReal:
		{
			tTVReal r = v.AsReal();
			tjs_uint64 bits;
			memcpy(&bits, &r, 8);
			w.U8(tvkReal); w.U64(bits);
			return true;
		}
		case tvtString:
		{
			const tTJSVariantString *s = v.AsStringNoAddRef();
			if(!s) { w.U8(tvkStringNull); return true; }
			w.U8(tvkString);
			w.Str((const tjs_char *)*s);
			return true;
		}
		case tvtOctet:
		{
			const tTJSVariantOctet *o = v.AsOctetNoAddRef();
			if(!o) { w.U8(tvkOctetNull); return true; }
			w.U8(tvkOctet);
			w.U32(o->GetLength());
			w.Bytes(o->GetData(), o->GetLength());
			return true;
		}
		case tvtObject:
		{
			tTJSVariantClosure clo = v.AsObjectClosureNoAddRef();
			if(!clo.Object) { Why = TJS_W("a null object with a context"); if(clo.ObjThis) return false; w.U8(tvkObjectNull); return true; }
			auto i = Index.find(clo.Object);
			if(i != Index.end())
			{
				if(clo.ObjThis)
				{
					auto t = Index.find(clo.ObjThis);
					Why = t != Index.end() ? TJS_W("a function with a context of this script") :
						clo.ObjThis->IsInstanceOf(0, NULL, NULL, TJS_W("Dictionary"), clo.ObjThis) == TJS_S_TRUE ?
						TJS_W("a function with a dictionary as its context") : TJS_W("a function with a context");
					return false;
				}
				w.U8(tvkContext); w.U32((tjs_uint32)i->second);
				return true;
			}
			// a constant array or dictionary: each made once, the closure (itself, itself)
			Why = TJS_W("an object that is not a constant array or dictionary");
			if(clo.ObjThis != clo.Object) return false;
			Why = TJS_W("an object referred to twice");
			if(!Seen.insert(clo.Object).second) return false;
			Why = TJS_W("an object that is not a constant array or dictionary");
			if(clo.Object->IsInstanceOf(0, NULL, NULL, TJS_W("Array"), clo.Object) == TJS_S_TRUE)
			{
				tTJSVariant count;
				if(TJS_FAILED(clo.Object->PropGet(0, TJS_W("count"), NULL, &count, clo.Object))) return false;
				tjs_int n = (tjs_int)count.AsInteger();
				w.U8(tvkConstArray); w.U32((tjs_uint32)n);
				for(tjs_int i = 0; i < n; i++)
				{
					tTJSVariant e;
					if(TJS_FAILED(clo.Object->PropGetByNum(0, i, &e, clo.Object))) return false;
					if(!PutValue(w, e)) return false;
				}
				return true;
			}
			if(clo.Object->IsInstanceOf(0, NULL, NULL, TJS_W("Dictionary"), clo.Object) == TJS_S_TRUE)
			{
				// the members in the order compiling set them (again for a name given twice)
				std::vector<ttstr> empty;
				auto d = DictOrder.find(clo.Object);
				const std::vector<ttstr> &names = d != DictOrder.end() ? d->second : empty;
				tjs_int count = 0;
				if(TJS_FAILED(clo.Object->GetCount(&count, NULL, NULL, clo.Object))) return false;
				std::set<ttstr> distinct(names.begin(), names.end());
				Why = TJS_W("a dictionary with members compiling did not set");
				if((tjs_int)distinct.size() != count) return false;
				w.U8(tvkConstDictionary); w.U32((tjs_uint32)names.size());
				for(const ttstr &name : names)
				{
					tTJSVariant e;
					if(TJS_FAILED(clo.Object->PropGet(0, name.c_str(), NULL, &e, clo.Object))) return false;
					w.Str(name.c_str());
					if(!PutValue(w, e)) return false;
				}
				return true;
			}
			return false;
		}
		default: Why = TJS_W("a value of an unknown type"); return false;
		}
	}

	static std::vector<tTJSInterCodeContext *> Contexts(tTJSScriptBlock *block)
	{
		return std::vector<tTJSInterCodeContext *>(block->InterCodeContextList.begin(),
			block->InterCodeContextList.end());
	}
	static tTJSInterCodeContext *TopLevel(tTJSScriptBlock *block) { return block->TopLevelContext; }
	static void ClearTopLevel(tTJSScriptBlock *block) { block->TopLevelContext = NULL; }

	bool Save(tTJSScriptBlock *block, tTJS3dvnWriter &w)
	{
		if(block->UsingPreProcessor) { Why = TJS_W("it uses the preprocessor"); return false; }
		if(!block->ContextStack.empty()) { Why = TJS_W("contexts left open"); return false; }
		std::vector<tTJSInterCodeContext *> list(block->InterCodeContextList.begin(),
			block->InterCodeContextList.end());
		for(size_t i = 0; i < list.size(); i++) Index[list[i]] = (tjs_int)i;
		auto idx = [&](const tTJSInterCodeContext *c) -> tjs_int32 {
			if(!c) return -1;
			auto i = Index.find(c);
			return i == Index.end() ? -2 : i->second;
		};
		w.U32((tjs_uint32)list.size());
		w.I32(idx(block->TopLevelContext));
		Why = TJS_W("the top level context not in the script");
		if(block->TopLevelContext && idx(block->TopLevelContext) < 0) return false;
		for(tTJSInterCodeContext *c : list)
		{
			Why = TJS_W("a context not committed");
			if(c->Properties || c->_DataArea || !c->DataArea) return false;
			Why = TJS_W("a context linked to one not in the script");
			w.U32((tjs_uint32)c->ContextType);
			w.Str(c->Name);
			tjs_int32 links[4] = { idx(c->Parent), idx(c->PropSetter), idx(c->PropGetter), idx(c->SuperClassGetter) };
			for(tjs_int32 l : links) { if(l == -2) return false; w.I32(l); }
			w.I32(c->MaxFrameCount); w.I32(c->MaxVariableCount); w.I32(c->VariableReserveCount);
			w.I32(c->FuncDeclArgCount); w.I32(c->FuncDeclUnnamedArgArrayBase); w.I32(c->FuncDeclCollapseBase);
			w.I32(c->FunctionRegisterCodePoint);
			w.U8(c->AsGlobalContextMode ? 1 : 0);
			w.U32((tjs_uint32)c->CodeAreaSize);
			if(c->CodeAreaSize) w.Bytes(c->CodeArea, sizeof(tjs_int32) * c->CodeAreaSize);
			w.U32((tjs_uint32)c->SourcePosArraySize);
			w.U8(c->SourcePosArraySorted ? 1 : 0);
			if(c->SourcePosArraySize) w.Bytes(c->SourcePosArray, sizeof(tTJSInterCodeContext::tSourcePos) * c->SourcePosArraySize);
			w.U32((tjs_uint32)c->SuperClassGetterPointer.size());
			for(tjs_int p : c->SuperClassGetterPointer) w.I32(p);
			w.U32((tjs_uint32)c->DataAreaSize);
		}
		// data after all contexts (they refer to each other)
		Why = TJS_W("a value it cannot keep");
		for(tTJSInterCodeContext *c : list)
			for(tjs_int i = 0; i < c->DataAreaSize; i++)
				if(!PutValue(w, c->DataArea[i])) return false;
		// (to a context freed since: nothing to do; of one freed since: its name set then, the
		// value replaced later, as compiling did)
		tjs_uint32 nreg = 0;
		for(auto &r : Registrations) if(r.Parent) nreg++;
		w.U32(nreg);
		for(size_t i = 0; i < Registrations.size(); i++)
		{
			const tReg &r = Registrations[i];
			if(!r.Parent) continue;
			tjs_int32 p = idx(r.Parent), ch = r.Child ? idx(r.Child) : -1;
			if(!r.Child)
			{
				// freed: a later one of its name must have taken its place
				bool replaced = false;
				for(size_t j = i + 1; j < Registrations.size() && !replaced; j++)
					replaced = Registrations[j].Parent == r.Parent && Registrations[j].Name == r.Name;
				Why = TJS_W("a member freed while compiling");
				if(!replaced) return false;
			}
			Why = TJS_W("a member registered to / from a context not in the script");
			if(p < 0 || ch == -2) return false;
			w.I32(p); w.I32(ch);
			w.Str(r.Name.c_str());
		}
		return true;
	}

	//-----------------------------------------------------------------------
	// loading: everything read and checked first, then the contexts made
	struct tCtx
	{
		tjs_int32 Type;
		bool HasName;
		std::vector<tjs_char> Name;
		tjs_int32 Links[4];
		tjs_int32 MaxFrame, MaxVar, VarReserve, ArgCount, UnnamedBase, CollapseBase, RegisterCodePoint;
		bool AsGlobal;
		std::vector<tjs_int32> Code;
		std::vector<tTJSInterCodeContext::tSourcePos> SrcPos;
		bool SrcSorted;
		std::vector<tjs_int> SuperPtr;
		tjs_uint32 DataSize;
	};
	struct tVal
	{
		int Kind;
		tjs_uint64 Num = 0;
		std::vector<tjs_char> Str;
		std::vector<unsigned char> Octet;
		std::vector<std::pair<std::vector<tjs_char>, tVal> > Items;   // array (no names) / dictionary
	};

	bool ReadValue(tTJS3dvnReader &r, tVal &v, tjs_uint32 nctx, int depth)
	{
		if(depth > 64) return false;
		v.Kind = r.U8();
		switch(v.Kind)
		{
		case tvkVoid: case tvkStringNull: case tvkOctetNull: case tvkObjectNull: break;
		case tvkInteger: case tvkReal: v.Num = r.U64(); break;
		case tvkString: if(!r.Str(v.Str)) return false; break;
		case tvkOctet:
		{
			tjs_uint32 n = r.U32();
			const unsigned char *b = r.Bytes(n);
			if(!b) return false;
			v.Octet.assign(b, b + n);
			break;
		}
		case tvkContext: v.Num = r.U32(); if(v.Num >= nctx) return false; break;
		case tvkConstArray: case tvkConstDictionary:
		{
			tjs_uint32 n = r.U32();
			if(!r.Need(n)) return false;
			v.Items.resize(n);
			for(auto &it : v.Items)
			{
				if(v.Kind == tvkConstDictionary && !r.Str(it.first)) return false;
				if(!ReadValue(r, it.second, nctx, depth + 1)) return false;
			}
			break;
		}
		default: return false;
		}
		return !r.Bad;
	}

	tTJSVariant MakeValue(const tVal &v, const std::vector<tTJSInterCodeContext *> &ctx)
	{
		switch(v.Kind)
		{
		case tvkInteger: return tTJSVariant((tjs_int64)v.Num);
		case tvkReal: { tTVReal d; memcpy(&d, &v.Num, 8); return tTJSVariant(d); }
		case tvkStringNull: return tTJSVariant(ttstr());
		case tvkString: return tTJSVariant(TJSMapGlobalStringMap(ttstr(&v.Str[0])));
		case tvkOctetNull: return tTJSVariant((const tjs_uint8 *)NULL, 0);
		case tvkOctet:
		{
			static const tjs_uint8 none = 0;
			return tTJSVariant(v.Octet.empty() ? &none : &v.Octet[0], (tjs_uint)v.Octet.size());
		}
		case tvkObjectNull: return tTJSVariant((iTJSDispatch2 *)NULL);
		case tvkContext: return tTJSVariant((iTJSDispatch2 *)ctx[v.Num]);
		case tvkConstArray:
		{
			// as the parser: TJSCreateArrayObject, then add(element) for each
			iTJSDispatch2 *dsp = TJSCreateArrayObject();
			tTJSVariant ret(dsp, dsp);
			dsp->Release();
			static tTJSString ss_add(TJS_W("add"));
			for(auto &it : v.Items)
			{
				tTJSVariant arg = MakeValue(it.second, ctx);
				tTJSVariant *args[1] = { &arg };
				ret.AsObjectClosureNoAddRef().FuncCall(0, ss_add.c_str(), ss_add.GetHint(), NULL, 1, args, NULL);
			}
			return ret;
		}
		case tvkConstDictionary:
		{
			// as the parser: TJSCreateDictionaryObject, then the members set in order
			iTJSDispatch2 *dsp = TJSCreateDictionaryObject();
			tTJSVariant ret(dsp, dsp);
			dsp->Release();
			for(auto &it : v.Items)
			{
				tTJSString membername(&it.first[0]);
				DictElement(dsp, membername.c_str());   // (noted for the check, KRKR_TJSCACHE_VERIFY)
				tTJSVariant val = MakeValue(it.second, ctx);
				ret.AsObjectClosureNoAddRef().PropSet(TJS_MEMBERENSURE, membername.c_str(),
					membername.GetHint(), &val, NULL);
			}
			return ret;
		}
		default: return tTJSVariant();
		}
	}

	bool Load(tTJSScriptBlock *block, const unsigned char *p, size_t n)
	{
		tTJS3dvnReader r(p, n);
		tjs_uint32 nctx = r.U32();
		tjs_int32 top = r.I32();
		if(r.Bad || nctx > (1u << 20) || top < -1 || top >= (tjs_int32)nctx) return false;
		std::vector<tCtx> cs(nctx);
		for(tCtx &c : cs)
		{
			c.Type = r.I32();
			if(c.Type < ctTopLevel || c.Type > ctSuperClassGetter) return false;
			c.HasName = r.Str(c.Name);
			for(tjs_int32 &l : c.Links) { l = r.I32(); if(l < -1 || l >= (tjs_int32)nctx) return false; }
			c.MaxFrame = r.I32(); c.MaxVar = r.I32(); c.VarReserve = r.I32();
			c.ArgCount = r.I32(); c.UnnamedBase = r.I32(); c.CollapseBase = r.I32();
			c.RegisterCodePoint = r.I32();
			c.AsGlobal = r.U8() != 0;
			tjs_uint32 k = r.U32();
			const unsigned char *b = r.Bytes((size_t)k * sizeof(tjs_int32));
			if(!b) return false;
			c.Code.resize(k);
			if(k) memcpy(&c.Code[0], b, (size_t)k * sizeof(tjs_int32));
			k = r.U32();
			c.SrcSorted = r.U8() != 0;
			b = r.Bytes((size_t)k * sizeof(tTJSInterCodeContext::tSourcePos));
			if(!b) return false;
			c.SrcPos.resize(k);
			if(k) memcpy(&c.SrcPos[0], b, (size_t)k * sizeof(tTJSInterCodeContext::tSourcePos));
			k = r.U32();
			if(!r.Need((size_t)k * 4)) return false;
			c.SuperPtr.resize(k);
			for(tjs_int &sp : c.SuperPtr) sp = r.I32();
			c.DataSize = r.U32();
			if(!r.Need(c.DataSize)) return false;
		}
		std::vector<std::vector<tVal> > data(nctx);
		for(tjs_uint32 i = 0; i < nctx; i++)
		{
			data[i].resize(cs[i].DataSize);
			for(tVal &v : data[i]) if(!ReadValue(r, v, nctx, 0)) return false;
		}
		tjs_uint32 nreg = r.U32();
		if(!r.Need((size_t)nreg * 8)) return false;
		struct tR { tjs_int32 Parent, Child; std::vector<tjs_char> Name; };
		std::vector<tR> regs(nreg);
		for(auto &g : regs)
		{
			g.Parent = r.I32(); g.Child = r.I32();
			if(g.Parent < 0 || g.Parent >= (tjs_int32)nctx || g.Child < -1 || g.Child >= (tjs_int32)nctx) return false;
			if(!r.Str(g.Name)) return false;
		}
		if(r.Bad || !r.AtEnd()) return false;

		// the contexts, in the order compiling made them
		std::vector<tTJSInterCodeContext *> ctx(nctx);
		std::vector<bool> owned(nctx, false);   // a super class getter: its class holds it
		for(tjs_uint32 i = 0; i < nctx; i++)
		{
			tCtx &c = cs[i];
			tjs_int32 *code = NULL;
			if(!c.Code.empty())
			{
				code = (tjs_int32 *)TJS_malloc(sizeof(tjs_int32) * c.Code.size());
				memcpy(code, &c.Code[0], sizeof(tjs_int32) * c.Code.size());
			}
			tTJSInterCodeContext::tSourcePos *srcpos = NULL;
			if(!c.SrcPos.empty())
			{
				srcpos = (tTJSInterCodeContext::tSourcePos *)TJS_malloc(sizeof(tTJSInterCodeContext::tSourcePos) * c.SrcPos.size());
				memcpy(srcpos, &c.SrcPos[0], sizeof(tTJSInterCodeContext::tSourcePos) * c.SrcPos.size());
			}
			tTJSVariant *dataarea = new tTJSVariant[c.DataSize];
			tTJSInterCodeContext *x = new tTJSInterCodeContext(block, c.HasName ? &c.Name[0] : NULL,
				(tTJSContextType)c.Type, code, (tjs_int)c.Code.size(), dataarea, (tjs_int)c.DataSize,
				c.MaxVar, c.VarReserve, c.MaxFrame, c.ArgCount, c.UnnamedBase, c.CollapseBase, c.SrcSorted,
				srcpos, (tjs_int)c.SrcPos.size(), c.SuperPtr);
			x->SourcePosArraySorted = c.SrcSorted;
			x->FunctionRegisterCodePoint = c.RegisterCodePoint;
			x->AsGlobalContextMode = c.AsGlobal;
			block->Add(x);
			if(c.Type != ctTopLevel) block->AddRef();
			ctx[i] = x;
		}
		for(tjs_uint32 i = 0; i < nctx; i++)
		{
			tCtx &c = cs[i];
			auto link = [&](int k) { return c.Links[k] >= 0 ? ctx[c.Links[k]] : NULL; };
			ctx[i]->SetCodeObject(link(0), link(1), link(2), link(3));
			if(c.Links[3] >= 0) owned[c.Links[3]] = true;
			for(tjs_uint32 d = 0; d < c.DataSize; d++) ctx[i]->DataArea[d] = MakeValue(data[i][d], ctx);
		}
		for(auto &g : regs)
		{
			tTJSInterCodeContext *parent = ctx[g.Parent];
			tTJSVariant val;
			if(g.Child >= 0) val = ctx[g.Child];
			Registrations.push_back(tReg{ parent, g.Child >= 0 ? ctx[g.Child] : NULL, ttstr(&g.Name[0]) });
			parent->PropSet(TJS_MEMBERENSURE|TJS_IGNOREPROP, &g.Name[0], NULL, &val, parent);
		}
		// the references compiling leaves: the block holds the top level context, a class its
		// super class getter, the rest are held by what refers to them
		for(tjs_uint32 i = 0; i < nctx; i++)
		{
			if((tjs_int32)i == top) block->TopLevelContext = ctx[i];
			else if(!owned[i]) ctx[i]->Release();
		}
		return true;
	}
};

// KRKR_TJSCACHE_VERIFY=1: each script loaded from the cache is also compiled, and the two
// compared: what they keep (as written to the cache) and every context's members in the order
// their tables list them
class tTJS3dvnEnumCallback : public tTJSDispatch
{
public:
	std::string *Out;
	const std::map<const iTJSDispatch2 *, tjs_int> *Index;
	tjs_error TJS_INTF_METHOD FuncCall(tjs_uint32 flag, const tjs_char *membername, tjs_uint32 *hint,
		tTJSVariant *result, tjs_int numparams, tTJSVariant **param, iTJSDispatch2 *objthis)
	{
		if(membername) return TJS_E_MEMBERNOTFOUND;
		std::string n;
		TVPUtf16ToUtf8(n, ttstr(*param[0]).AsStdString());
		*Out += n + "/" + std::to_string((tjs_int)*param[1]) + "=";
		if(numparams > 2)
		{
			const tTJSVariant &v = *param[2];
			*Out += std::to_string((int)v.Type());
			if(v.Type() == tvtObject)
			{
				auto i = Index->find(v.AsObjectClosureNoAddRef().Object);
				*Out += i != Index->end() ? "#" + std::to_string(i->second) : "obj";
				*Out += v.AsObjectClosureNoAddRef().ObjThis ? "+this" : "";
			}
		}
		*Out += ";";
		if(result) *result = (tjs_int)1;
		return TJS_S_OK;
	}
};
static std::string TJS3dvnMemberPrint(tTJSScriptBlock *block)
{
	std::string out;
	std::map<const iTJSDispatch2 *, tjs_int> index;
	std::vector<tTJSInterCodeContext *> list = tTJS3dvnCompileCache::Contexts(block);
	for(size_t i = 0; i < list.size(); i++) index[list[i]] = (tjs_int)i;
	tTJS3dvnEnumCallback *cb = new tTJS3dvnEnumCallback();
	cb->Out = &out;
	cb->Index = &index;
	tTJSVariantClosure clo(cb, NULL);
	for(tTJSInterCodeContext *c : list)
	{
		out += "|";
		c->EnumMembers(TJS_IGNOREPROP, &clo, c);
	}
	cb->Release();
	return out;
}

// the cache file
class tTJS3dvnCacheFile
{
public:
	bool Tried = false, On = false;
	std::string Path;
	FILE *Out = NULL;
	std::vector<unsigned char> Data;   // the file as read at start
	std::unordered_multimap<tjs_uint64, size_t> Records;   // key -> offset of the record's payload in Data
	tjs_uint64 Build = 0;
	tjs_int Hits = 0, Stored = 0;
	bool Verify = false;

	void Check(tTJSScriptBlock *loaded, tTJS3dvnCompileCache &cache, const unsigned char *payload,
		size_t size, const tjs_char *text, tjs_uint8 flags)
	{
		const tjs_char *name = loaded->GetName() ? loaded->GetName() : TJS_W("anonymous");
		// the loaded block, saved again
		tTJS3dvnWriter wl;
		cache.Index.clear(); cache.Seen.clear();
		bool okl = cache.Save(loaded, wl);
		std::string ml = TJS3dvnMemberPrint(loaded);
		// the same text compiled
		tTJSScriptBlock *fresh = new tTJSScriptBlock(loaded->GetTJS());
		tjs_char *rewritten = TJS3dvnRewriteScript(loaded->GetTJS(), text);
		tTJS3dvnCompileCache rec;
		TJS3dvnRecorder = &rec;
		bool okc = false;
		std::string mc;
		tTJS3dvnWriter wc;
		try
		{
			fresh->Parse(rewritten ? rewritten : text, (flags & 1) != 0, (flags & 2) != 0);
			TJS3dvnRecorder = NULL;
			okc = rec.Save(fresh, wc);
			mc = TJS3dvnMemberPrint(fresh);
		}
		catch(...) { TJS3dvnRecorder = NULL; }
		delete [] rewritten;
		bool same = okl && okc && wl.B.size() == size && !memcmp(wl.B.data(), payload, size) &&
			wc.B == wl.B && ml == mc;
		TVPAddImportantLog(ttstr(TJS_W("(3DVN) compiled script cache check: ")) + name +
			(same ? TJS_W(" same") : TJS_W(" DIFFERENT")) + TJS_W(" (") + ttstr((tjs_int)size) +
			TJS_W(" bytes, ") + ttstr((tjs_int)ml.size()) + TJS_W(" member chars)"));
		if(!same)
			fprintf(stderr, "(3DVN) cache check %s: saved %d/%d loaded-saved %d (%d) compiled-saved %d (%d) members %d\n",
				"", (int)okl, (int)okc, (int)(wl.B.size() == size && !memcmp(wl.B.data(), payload, size)),
				(int)wl.B.size(), (int)(wc.B == wl.B), (int)wc.B.size(), (int)(ml == mc));
		// let the compiled one go as SetText would
		tTJSInterCodeContext *top = tTJS3dvnCompileCache::TopLevel(fresh);
		if(top) top->Release();   // (its contexts and the block go with what held them)
		tTJS3dvnCompileCache::ClearTopLevel(fresh);
		fresh->Release();
	}

	static bool MakeDirs(const std::string &dir)
	{
		std::string p;
		for(size_t i = 0; i <= dir.size(); i++)
		{
			if(i == dir.size() || dir[i] == '/')
			{
				if(!p.empty() && mkdir(p.c_str(), 0700) != 0 && errno != EEXIST) return false;
			}
			if(i < dir.size()) p += dir[i];
		}
		return true;
	}

	// the engine build: the GNU build id of the program / library this is in (a hash of its
	// contents the linker puts in), else its file's size and time
	struct tBuildIdSearch { const void *Addr; tjs_uint64 Hash; bool Found; };
	static int BuildIdPhdr(struct dl_phdr_info *info, size_t, void *data)
	{
		tBuildIdSearch *s = (tBuildIdSearch *)data;
		bool mine = false;
		for(int i = 0; i < info->dlpi_phnum; i++)
		{
			const ElfW(Phdr) &ph = info->dlpi_phdr[i];
			uintptr_t lo = info->dlpi_addr + ph.p_vaddr;
			if(ph.p_type == PT_LOAD && (uintptr_t)s->Addr >= lo && (uintptr_t)s->Addr < lo + ph.p_memsz) mine = true;
		}
		if(!mine) return 0;
		for(int i = 0; i < info->dlpi_phnum; i++)
		{
			const ElfW(Phdr) &ph = info->dlpi_phdr[i];
			if(ph.p_type != PT_NOTE) continue;
			const unsigned char *p = (const unsigned char *)(info->dlpi_addr + ph.p_vaddr), *e = p + ph.p_memsz;
			while(p + sizeof(ElfW(Nhdr)) <= e)
			{
				const ElfW(Nhdr) *n = (const ElfW(Nhdr) *)p;
				const unsigned char *name = p + sizeof(ElfW(Nhdr));
				const unsigned char *desc = name + ((n->n_namesz + 3) & ~3u);
				if(desc + n->n_descsz > e) break;
				if(n->n_type == NT_GNU_BUILD_ID && n->n_namesz == 4 && !memcmp(name, "GNU", 4) && n->n_descsz)
				{
					s->Hash = TJS3dvnHashBytes(desc, n->n_descsz, s->Hash);
					s->Found = true;
					return 1;
				}
				p = desc + ((n->n_descsz + 3) & ~3u);
			}
		}
		return 1;
	}
	static tjs_uint64 BuildId()
	{
		tjs_uint64 h = TJS3dvnHashBytes(__DATE__ __TIME__, sizeof(__DATE__ __TIME__));
		h = TJS3dvnMix(h, sizeof(void *) * 256 + sizeof(tTJSVariant));
		tBuildIdSearch search = { (const void *)&TJS3dvnHashBytes, h, false };
		dl_iterate_phdr(BuildIdPhdr, &search);
		if(search.Found) return search.Hash;
		Dl_info info;
		if(dladdr((void *)&TJS3dvnHashBytes, &info) && info.dli_fname)
		{
			std::string f = info.dli_fname;
			size_t bang = f.find("!/");
			if(bang != std::string::npos) f = f.substr(0, bang);
			struct stat st;
			if(stat(f.c_str(), &st) == 0)
			{
				h = TJS3dvnMix(h, (tjs_uint64)st.st_size);
				h = TJS3dvnMix(h, (tjs_uint64)st.st_mtime);
				h = TJS3dvnHashBytes(f.data(), f.size(), h);
			}
		}
		return h;
	}

	void Open()
	{
		Tried = true;
		const char *env = getenv("KRKR_TJSCACHE");
		std::string dir;
		if(env && *env)
		{
			if(!strcmp(env, "0") || !strcmp(env, "no") || !strcmp(env, "off")) return;
			dir = env;
		}
		else
		{
#if defined(__ANDROID__)
			const char *files = SDL_AndroidGetInternalStoragePath();   // .../files
			if(!files) return;
			dir = files;
			size_t slash = dir.rfind('/');
			if(slash != std::string::npos) dir = dir.substr(0, slash);
			dir += "/cache/krkr-tjs";
#else
			const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
			if(xdg && *xdg) dir = std::string(xdg) + "/krkrsdl2-3dvn";
			else if(home && *home) dir = std::string(home) + "/.cache/krkrsdl2-3dvn";
			else return;
#endif
		}
		if(!MakeDirs(dir)) return;
		// one file per game (its folder), the same game's scripts in it
		std::string project;
		TVPUtf16ToUtf8(project, TVPProjectDir.AsStdString());
		char name[64];
		snprintf(name, sizeof(name), "/tjs-%016llx.bin",
			(unsigned long long)TJS3dvnHashBytes(project.data(), project.size()));
		Path = dir + name;
		Build = BuildId();
		const char *verify = getenv("KRKR_TJSCACHE_VERIFY");
		Verify = verify && *verify && strcmp(verify, "0");

		// read what is there: the header (this build), then whole records
		FILE *in = fopen(Path.c_str(), "rb");
		size_t good = 0;
		if(in)
		{
			fseek(in, 0, SEEK_END);
			long size = ftell(in);
			fseek(in, 0, SEEK_SET);
			if(size > 0 && (size_t)size <= TJS3dvnCacheMaxFile)
			{
				Data.resize((size_t)size);
				if(fread(&Data[0], 1, Data.size(), in) != Data.size()) Data.clear();
			}
			fclose(in);
		}
		if(Data.size() >= 16 && !memcmp(&Data[0], TJS3dvnCacheMagic, 8))
		{
			tjs_uint64 b;
			memcpy(&b, &Data[8], 8);
			if(b == Build)
			{
				good = 16;
				while(Data.size() - good >= 24)
				{
					tjs_uint32 magic, len;
					tjs_uint64 key, sum;
					memcpy(&magic, &Data[good], 4); memcpy(&len, &Data[good + 4], 4);
					memcpy(&key, &Data[good + 8], 8); memcpy(&sum, &Data[good + 16], 8);
					if(magic != TJS3dvnRecordMagic || Data.size() - good - 24 < len) break;
					if(TJS3dvnHashBytes(&Data[good + 24], len) != sum) break;
					Records.insert(std::make_pair(key, good + 24));
					good += 24 + (size_t)len;
				}
			}
		}
		// append after the last good record (or start over)
		if(good == 0)
		{
			Data.clear();
			Out = fopen(Path.c_str(), "wb");
			if(!Out) return;
			fwrite(TJS3dvnCacheMagic, 1, 8, Out);
			fwrite(&Build, 1, 8, Out);
			fflush(Out);
		}
		else
		{
			if(good < Data.size() && truncate(Path.c_str(), (off_t)good) != 0) return;
			Out = fopen(Path.c_str(), "ab");
			if(!Out) return;
		}
		On = true;
		TVPAddImportantLog(ttstr(TJS_W("(3DVN) compiled scripts kept in ")) + ttstr(Path.c_str()) +
			TJS_W(": ") + ttstr((tjs_int)Records.size()) + TJS_W(" there"));
	}

	static tjs_uint64 Key(const tjs_char *text, size_t len, bool isexpr, bool resultneeded)
	{
		tjs_uint64 h = TJS3dvnHashBytes(text, len * sizeof(tjs_char));
		h = TJS3dvnMix(h, (isexpr ? 1 : 0) | (resultneeded ? 2 : 0) |
			(TJSUnaryAsteriskIgnoresPropAccess ? 4 : 0) | (TJSWarnOnNonGlobalEvalOperator ? 8 : 0));
		return h;
	}

	// a record's payload: flags, the text, the compiled block
	bool Find(tTJSScriptBlock *block, tjs_uint64 key, const tjs_char *text, size_t len, tjs_uint8 flags)
	{
		auto range = Records.equal_range(key);
		for(auto i = range.first; i != range.second; ++i)
		{
			const unsigned char *p = &Data[i->second];
			tjs_uint32 reclen;
			memcpy(&reclen, p - 20, 4);
			if(reclen < 5 + len * sizeof(tjs_char)) continue;
			tjs_uint32 textlen;
			memcpy(&textlen, p + 1, 4);
			if(p[0] != flags || textlen != len || memcmp(p + 5, text, len * sizeof(tjs_char))) continue;
			size_t head = 5 + len * sizeof(tjs_char) + 1;   // (+ whether it calls the native helpers)
			if(reclen < head) continue;
			tTJS3dvnCompileCache cache;
			if(cache.Load(block, p + head, reclen - head))
			{
				if(p[head - 1]) TJS3dvnRegisterHelpers(block->GetTJS());
				Hits++;
				if(Verify) Check(block, cache, p + head, reclen - head, text, flags);
				return true;
			}
		}
		return false;
	}

	void Store(tjs_uint64 key, const tjs_char *text, size_t len, tjs_uint8 flags, bool helpers,
		const tTJS3dvnWriter &w)
	{
		if(!Out) return;
		tTJS3dvnWriter rec;
		rec.U8(flags);
		rec.U32((tjs_uint32)len);
		rec.Bytes(text, len * sizeof(tjs_char));
		rec.U8(helpers ? 1 : 0);
		rec.Bytes(w.B.data(), w.B.size());
		tTJS3dvnWriter head;
		head.U32(TJS3dvnRecordMagic);
		head.U32((tjs_uint32)rec.B.size());
		head.U64(key);
		head.U64(TJS3dvnHashBytes(rec.B.data(), rec.B.size()));
		fwrite(head.B.data(), 1, head.B.size(), Out);
		fwrite(rec.B.data(), 1, rec.B.size(), Out);
		fflush(Out);
		Stored++;
	}
};
static tTJS3dvnCacheFile TJS3dvnCache;

// in place of tTJSScriptBlock::Parse in SetText
static double TJS3dvnCompileMs = 0, TJS3dvnLoadMs = 0;
static void TJS3dvnLogTime(tTJSScriptBlock *block, const tjs_char *what, Uint64 t0, double &sum)
{
	double ms = (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency();
	sum += ms;
	char buf[96];
	snprintf(buf, sizeof(buf), " in %.2f ms (in all: compiled %.1f ms, loaded %.1f ms)", ms,
		TJS3dvnCompileMs, TJS3dvnLoadMs);
	TVPAddLog(ttstr(TJS_W("(3DVN) script ")) + (block->GetName() ? block->GetName() : TJS_W("anonymous")) +
		TJS_W(" ") + what + ttstr(buf));
}

void TJS3dvnParse(tTJSScriptBlock *block, const tjs_char *text, bool isexpr, bool resultneeded)
{
	Uint64 t0 = SDL_GetPerformanceCounter();
	size_t len = TJS_strlen(text);
	bool cacheable = !isexpr && len >= TJS3dvnCacheMinText && !TJS3dvnRecorder;
	if(cacheable && !TJS3dvnCache.Tried) TJS3dvnCache.Open();
	cacheable = cacheable && TJS3dvnCache.On;
	tjs_uint8 flags = (isexpr ? 1 : 0) | (resultneeded ? 2 : 0);
	tjs_uint64 key = 0;
	if(cacheable)
	{
		key = tTJS3dvnCacheFile::Key(text, len, isexpr, resultneeded);
		if(TJS3dvnCache.Find(block, key, text, len, flags))
		{
			TJS3dvnLogTime(block, TJS_W("loaded"), t0, TJS3dvnLoadMs);
			return;
		}
	}
	tjs_char *rewritten = TJS3dvnRewriteScript(block->GetTJS(), text);
	tTJS3dvnCompileCache rec;
	if(cacheable) TJS3dvnRecorder = &rec;
	try
	{
		block->Parse(rewritten ? rewritten : text, isexpr, resultneeded);
	}
	catch(...)
	{
		if(cacheable) TJS3dvnRecorder = NULL;
		delete [] rewritten;
		throw;
	}
	if(cacheable) TJS3dvnRecorder = NULL;
	bool helpers = rewritten != NULL;
	delete [] rewritten;
	if(cacheable)
	{
		tTJS3dvnWriter w;
		if(rec.Save(block, w)) TJS3dvnCache.Store(key, text, len, flags, helpers, w);
		else TVPAddLog(ttstr(TJS_W("(3DVN) compiled script not kept: ")) + rec.Why + TJS_W(" (") +
			(block->GetName() ? block->GetName() : TJS_W("anonymous")) + TJS_W(")"));
	}
	if(len >= TJS3dvnCacheMinText && !isexpr) TJS3dvnLogTime(block, TJS_W("compiled"), t0, TJS3dvnCompileMs);
}

} // namespace TJS
