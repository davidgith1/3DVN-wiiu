"""Steins;Gate (Steam) SC3 scripts: the instruction layouts its scripts use, and a decoder.

The table was found from Impacto's opcode numbering (ISC licence) and 3DVN's Never7 SC3 work,
checked so that every code block of the 190 Steam scripts decodes. No game data is here."""
import struct

class Bad(Exception):
    pass

class Reader:
    def __init__(self, d, i):
        self.d, self.i = d, i

    def u8(self):
        v = self.d[self.i]
        self.i += 1
        return v

    def u16(self):
        v = struct.unpack("<H", self.d[self.i:self.i + 2])[0]
        self.i += 2
        return v

    def u32(self):
        v = struct.unpack("<I", self.d[self.i:self.i + 4])[0]
        self.i += 4
        return v

    def expr(self):
        """an expression -> its value if a plain number, else the string 'x'"""
        d, toks = self.d, []
        n = 0
        while d[self.i] != 0:
            b = d[self.i]
            if b < 0x80:
                toks.append(None)
                self.i += 2
            else:
                t = b & 0x60
                if t == 0:
                    v, k = b & 0x1F, 2
                elif t == 0x20:
                    v, k = ((b & 0x1F) << 8) + d[self.i + 1], 3
                elif t == 0x40:
                    v, k = ((b & 0x1F) << 16) + (d[self.i + 2] << 8) + d[self.i + 1], 4
                else:
                    v, k = struct.unpack("<i", d[self.i + 1:self.i + 5])[0], 6
                toks.append(v)
                self.i += k
            n += 1
            if n > 64:
                raise Bad("expression too long")
        self.i += 1
        return toks[0] if len(toks) == 1 and toks[0] is not None else "x"

    def cstr(self):
        j = self.d.index(b"\0", self.i)
        s = self.d[self.i:j]
        self.i = j + 1
        return s

def L(spec):
    """a fixed layout: B u8, H u16, I u32, E expression, S C string"""
    def run(r):
        out = []
        for c in spec:
            out.append({"B": r.u8, "H": r.u16, "I": r.u32, "E": r.expr, "S": r.cstr}[c]())
        return out
    return run

def typed(cases, default=None):
    """first a type byte; then cases[type] (a layout string or function)"""
    def run(r):
        t = r.u8()
        spec = cases.get(t, default)
        if spec is None:
            raise Bad(f"type {t}")
        rest = spec(r) if callable(spec) else L(spec)(r)
        return [t] + rest
    return run

def mes(r):
    t = r.u8()
    out = [t]
    if t & 1:
        out.append(r.expr())
    out.append(r.expr())
    if t & 2:
        out.append(r.expr())
    out.append(r.expr() if t & 0x80 else r.u16())
    return out

def system_mes(r):
    """modes: +0x80 = message number (MSB), +0x40 = an extra expression; 0x0B-0x11 = 1-7
    of the titled kind; arguments: 2, 9 one expression, 3 / 4 the message"""
    mode = r.u8()
    t = mode & 0x3F
    if 0x0B <= t <= 0x11:
        t -= 0x0A
    out = [mode]
    if t in (2, 9):
        return out + [r.expr()]
    if t in (3, 4):
        if mode & 0x80:
            if mode & 0x40:
                out.append(r.expr())
            out.append(r.expr())
        else:
            out.append(r.u16())
        return out
    if t in (0, 1, 5, 6, 7, 8):
        return out
    raise Bad(f"SystemMes type {t}")

def bgm_play(r):
    loop = r.u8()
    out = [loop, r.expr()]
    if loop == 2:
        out.append(r.expr())
    return out


NAMES = {
    (0x00, 0x00): 'InstEnd',
    (0x00, 0x01): 'InstCreateThread',
    (0x00, 0x04): 'InstScriptLoad',
    (0x00, 0x05): 'InstWait',
    (0x00, 0x06): 'InstHalt',
    (0x00, 0x07): 'InstJump',
    (0x00, 0x08): 'InstJumpTable',
    (0x00, 0x0a): 'InstIf',
    (0x00, 0x0b): 'InstCall',
    (0x00, 0x0c): 'InstJumpFar',
    (0x00, 0x0d): 'InstCallFar',
    (0x00, 0x0e): 'InstReturn',
    (0x00, 0x0f): 'InstLoop',
    (0x00, 0x10): 'InstFlagOnJump',
    (0x00, 0x11): 'InstFlagOnWait',
    (0x00, 0x12): 'InstSetFlag',
    (0x00, 0x13): 'InstResetFlag',
    (0x00, 0x15): 'InstKeyOnJump',
    (0x00, 0x18): 'InstMemberWrite',
    (0x00, 0x19): 'InstThreadControl',
    (0x00, 0x1a): 'InstGetSelfPointer',
    (0x00, 0x1b): 'InstLoadJump',
    (0x00, 0x1f): 'InstSwitch',
    (0x00, 0x20): 'InstCase',
    (0x00, 0x21): 'InstBGMplay',
    (0x00, 0x22): 'InstBGMstop',
    (0x00, 0x23): 'InstSEplayMO6',
    (0x00, 0x24): 'InstSEstop',
    (0x00, 0x25): 'InstPadAct',
    (0x00, 0x26): 'InstSSEplay',
    (0x00, 0x28): 'InstCopyThreadWork',
    (0x00, 0x29): 'InstUPLmenuUI',
    (0x00, 0x2a): 'InstUnk002A',
    (0x00, 0x1d): 'InstUnk001D',   # one expression (SG09_04: 500)   # one byte; the patch's scripts after AutoSaveOld (chapter openings)
    (0x00, 0x2e): 'InstPresence',
    (0x00, 0x2f): 'InstSetAchievement',
    (0x00, 0x30): 'InstSetPlayer',
    (0x00, 0x31): 'InstVoiceTableLoadMaybe',
    (0x00, 0x32): 'InstSetPadCustom',
    (0x00, 0x33): 'InstMwait',
    (0x00, 0x34): 'InstTerminate',
    (0x00, 0x38): 'InstVoiceStop',
    (0x00, 0x3a): 'InstBGMduelPlay',
    (0x00, 0x3b): 'InstSNDpause',
    (0x00, 0x3d): 'InstDebugPrint',
    (0x00, 0x3e): 'InstResetSoundAll',
    (0x00, 0x3f): 'InstSNDloadStop',
    (0x00, 0x40): 'InstBGMstopWait',
    (0x00, 0x43): 'InstSystemMes',
    (0x00, 0x44): 'InstSystemMenu',
    (0x00, 0x46): 'InstGetSystemStatus',
    (0x01, 0x00): 'InstCreateSurf',
    (0x01, 0x02): 'InstLoadPic',
    (0x01, 0x05): 'InstDummy',
    (0x01, 0x09): 'InstDummy',
    (0x01, 0x0b): 'InstMesVoiceWait',
    (0x01, 0x0c): 'InstMes',
    (0x01, 0x0d): 'InstMesMain',
    (0x01, 0x0e): 'InstSetMesModeFormat',
    (0x01, 0x0f): 'InstSetNGmoji',
    (0x01, 0x10): 'InstMesRev',
    (0x01, 0x11): 'InstMessWindow',
    (0x01, 0x14): 'InstSysSel',
    (0x01, 0x21): 'InstSetTextTable',
    (0x01, 0x22): 'InstPlayMovie',
    (0x01, 0x23): 'InstMovieMain',
    (0x01, 0x24): 'InstLoadMovie',
    (0x01, 0x25): 'InstSetRevMes',
    (0x02, 0x00): '?',
    (0x07, 0x72): '?',
    (0x10, 0x00): 'InstMSinit',
    (0x10, 0x01): 'InstBGload',
    (0x10, 0x02): 'InstBGswap',
    (0x10, 0x04): 'InstBGsetLink',
    (0x10, 0x05): 'InstCHAload',
    (0x10, 0x06): 'InstCHAswap',
    (0x10, 0x0b): 'InstCharaLayerLoad',
    (0x10, 0x0d): 'InstCHAmove',
    (0x10, 0x10): 'InstBGrelease',
    (0x10, 0x11): 'InstCHArelease',
    (0x10, 0x13): 'InstOption',
    (0x10, 0x14): 'InstSystemDataReset',
    (0x10, 0x1b): 'InstHelp',
    (0x10, 0x1d): 'InstSoundMenu',
    (0x10, 0x1f): 'InstAlbum',
    (0x10, 0x20): 'InstMovieMode',
    (0x10, 0x22): 'InstAutoSaveOld',
    (0x10, 0x23): 'InstSaveMenu',
    (0x10, 0x24): 'InstLoadData',
    (0x10, 0x27): 'InstEncyclopedia',
    (0x10, 0x28): 'InstSetPlayMode',
    (0x10, 0x29): 'InstSetEVflag',
    (0x10, 0x2a): 'InstSetCutin',
    (0x10, 0x2d): 'InstAchChkTitle',
    (0x10, 0x30): 'InstBGeffectWave',
    (0x10, 0x33): 'InstTips',
    (0x10, 0x37): 'InstPhoneSG',
    (0x10, 0x38): 'InstUnk1038Darling',
    (0x10, 0x3f): 'InstDummy',
    (0x13, 0xa9): '?',
}

OPS = {
    (0x00, 0x00): L(''),
    (0x00, 0x01): L('EEH'),
    (0x00, 0x04): L('EE'),
    (0x00, 0x05): L('E'),
    (0x00, 0x06): L(''),
    (0x00, 0x07): L('H'),
    (0x00, 0x08): L('EH'),
    (0x00, 0x0a): L('BEH'),
    (0x00, 0x0b): L('HH'),
    (0x00, 0x0c): L('EH'),
    (0x00, 0x0d): L('EHH'),
    (0x00, 0x0e): L(''),
    (0x00, 0x0f): L('HE'),
    (0x00, 0x10): L('BEH'),
    (0x00, 0x11): L('BE'),
    (0x00, 0x12): L('E'),
    (0x00, 0x13): L('E'),
    (0x00, 0x15): L('BEEH'),
    (0x00, 0x18): L('EE'),
    (0x00, 0x19): L('EE'),
    (0x00, 0x1a): L(''),
    (0x00, 0x1b): L('EH'),
    (0x00, 0x1f): L('E'),
    (0x00, 0x20): L('EH'),
    (0x00, 0x21): bgm_play,
    (0x00, 0x22): L('B'),
    (0x00, 0x23): L('BBEE'),
    (0x00, 0x24): L('B'),
    (0x00, 0x25): L('EEE'),
    (0x00, 0x26): L('E'),
    (0x00, 0x28): L('EEEE'),
    (0x00, 0x29): L('B'),
    (0x00, 0x2a): L('B'),
    (0x00, 0x1d): L('E'),
    (0x00, 0x2e): L('BE'),
    (0x00, 0x2f): L('BE'),
    (0x00, 0x30): L('B'),
    (0x00, 0x31): L('E'),
    (0x00, 0x32): L(''),
    (0x00, 0x33): L('EE'),
    (0x00, 0x34): L(''),
    (0x00, 0x38): L('BE'),
    (0x00, 0x3a): L('BEE'),
    (0x00, 0x3b): L('B'),
    (0x00, 0x3d): L('EE'),
    (0x00, 0x3e): L(''),
    (0x00, 0x3f): L(''),
    (0x00, 0x40): L(''),
    (0x00, 0x43): system_mes,
    (0x00, 0x44): L('B'),
    (0x00, 0x46): L('E'),
    (0x01, 0x00): L('BHE'),
    (0x01, 0x02): L('EEE'),
    (0x01, 0x05): typed({0: 'EE', 1: 'EE', 2: 'EEE', 3: 'EEEE', 4: 'EEEE', 5: 'EEEE', 6: 'EEEE', 10: 'EEEEEE'}, default=None),
    (0x01, 0x09): typed({0: 'H', 1: 'HE', 2: 'E', 128: 'H', 129: 'HE', 130: 'E'}, default=None),
    (0x01, 0x0b): L(''),
    (0x01, 0x0c): mes,
    (0x01, 0x0d): L('B'),
    (0x01, 0x0e): L('EH'),
    (0x01, 0x0f): L('HH'),
    (0x01, 0x10): L('B'),
    (0x01, 0x11): typed({0: '', 1: '', 2: '', 3: '', 4: '', 5: 'E', 6: 'E', 7: 'E'}, default=None),
    (0x01, 0x14): typed({}, default=''),
    (0x01, 0x21): L('EH'),
    (0x01, 0x22): typed({99: 'EEEE'}, default='BEE'),
    (0x01, 0x23): L('B'),
    (0x01, 0x24): L('EE'),
    (0x01, 0x25): L('BE'),
    (0x02, 0x00): L('EEEEEEEEEEEE'),
    (0x07, 0x72): L('B'),
    (0x10, 0x00): L('E'),
    (0x10, 0x01): L('EE'),
    (0x10, 0x02): L('EE'),
    (0x10, 0x04): L('BEEE'),
    (0x10, 0x05): L('BEE'),
    (0x10, 0x06): L('EE'),
    (0x10, 0x0b): L(''),
    (0x10, 0x0d): L('EH'),
    (0x10, 0x10): L('E'),
    (0x10, 0x11): L('E'),
    (0x10, 0x13): L('B'),
    (0x10, 0x14): L('B'),
    (0x10, 0x1b): L('B'),
    (0x10, 0x1d): L('B'),
    (0x10, 0x1f): L('B'),
    (0x10, 0x20): L('B'),
    (0x10, 0x22): typed({10: 'H'}, default=''),
    (0x10, 0x23): typed({0: 'B'}, default=''),
    (0x10, 0x24): typed({0: 'EE'}, default=''),
    (0x10, 0x27): L('BE'),
    (0x10, 0x28): L('E'),
    (0x10, 0x29): L('E'),   # an expression (SG10_11C: 8e 00 00 = 14; 'BE' only matched by chance)
    (0x10, 0x2a): L('BEEE'),
    (0x10, 0x2d): L(''),
    (0x10, 0x30): typed({0: '', 1: 'EEEEE', 2: 'EEEEE', 3: 'EEEEE', 4: 'EEEEEE', 5: 'EEEEEE', 10: '', 11: 'EEEEE', 12: 'EEEEEE'}, default=None),
    (0x10, 0x33): typed({4: 'HB'}, default=''),
    (0x10, 0x37): typed({0: 'BE', 1: 'BE', 2: 'BEH', 3: 'BEH', 4: 'HHHHHH', 5: '', 15: 'E', 16: 'E', 18: 'EE', 20: 'EEEE', 21: 'EEEE', 6: '', 9: '', 10: '', 19: '', 22: '', 23: '', 24: '', 30: ''}, default=None),
    (0x10, 0x38): L('B'),
    (0x10, 0x3f): L('B'),
    (0x13, 0xa9): L('B'),
}
