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
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#include "tjs.h"
#include "tjsNative.h"
#include "tjsScriptBlock.h"
#include "DebugIntf.h"
#include <string.h>
#include <vector>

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
tjs_char * TJS3dvnRewriteScript(tTJS *owner, const tjs_char *text)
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

} // namespace TJS
