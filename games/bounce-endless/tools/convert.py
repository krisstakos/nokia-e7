#!/usr/bin/env python3
"""Turn the original ARM programs into assembler the normal linker can place.

  convert.py original/ out.S

Bounce3D.exe and its 3D library are ARM code already, so nothing is translated:
every word is copied, and the words the E32 relocation tables name become
`.word symbol + offset`. The linker (and the phone's loader) then put the code
anywhere. Import slots get our functions (src/imports.S, src/platform.c), and
the PATCH tables below hang our own code into the game.
"""
import struct, sys, os

CODE, DATA = 0x8000, 0x400000

# (dll, ordinal) -> name. From the Symbian SDK's import libraries, except the
# N-Gage ones (runtime, ngiutil, ArenaEnv, BBVdl), which were named by use.
NAMES = {
 'dfpaeabi': {1:'cdcmpeq',2:'cdcmple',3:'cdrcmple',4:'cfcmpeq',5:'cfcmple',6:'cfrcmple',7:'d2f',8:'d2iz',
   12:'dadd',20:'dmul',24:'f2d',25:'f2iz',27:'f2uiz',29:'fadd',36:'fdiv',37:'fmul',39:'frsub',40:'fsub',
   41:'i2d',42:'i2f',45:'ui2d',46:'ui2f',48:'ul2f'},
 'drtaeabi': {135:'idivmod',139:'ldivmod',143:'memclr',144:'memclr',146:'memcpy',147:'memcpy',149:'memmove',
   152:'memset_aeabi',155:'uidivmod',158:'unwind_pr',159:'unwind_pr',167:'vec_ctor_nocookie_nodtor',168:'vec_delete',
   177:'cxa_allocate_exception',180:'cxa_begin_catch',182:'cxa_call_unexpected',183:'cxa_end_catch',
   184:'cxa_end_cleanup',187:'cxa_guard_acquire',188:'cxa_guard_release',189:'cxa_pure_virtual',191:'cxa_throw',
   192:'cxa_vec_cctor',194:'cxa_vec_ctor',198:'cxa_vec_dtor',200:'cxa_vec_new2',204:'zero',206:'dummy_typeinfo'},
 'drtrvct2_2': {28:'arm_switch8',44:'ll_addls',49:'ll_cmpge',51:'ll_cmpu',60:'ll_neg'},
 'euser': {196:'zero',585:'zero',613:'zero',641:'exit',650:'panic',669:'panic',1360:'zero',2060:'zero',2061:'zero',2082:'zero'},
 'libc': {2:'zero',31:'asctime',57:'zero',72:'exit',75:'fclose',81:'zero',90:'fopen',92:'zero',98:'free',113:'zero',
   182:'isalpha',185:'isdigit',187:'islower',191:'isspace',193:'isupper',216:'localtime',219:'minus1',221:'malloc',
   232:'memcmp',239:'zero',248:'nanosleep',259:'zero',270:'rand',271:'rand',272:'minus1',340:'sprintf',341:'zero',
   346:'strcasecmp',348:'strcat',349:'strchr',350:'strcmp',352:'strcpy',358:'zero',361:'strlen',364:'strncmp',
   371:'strrchr',378:'strtok',380:'strtol',384:'strtoul',390:'swprintf',397:'time',401:'tolower',402:'toupper',
   413:'zero',440:'wcscat',444:'wcscpy',448:'wcslen',457:'zero',489:'minus1'},
 'libm': {4:'infinite',23:'acosf',31:'atan2',32:'atan2f',33:'atanf',44:'cosf',59:'fabsf',67:'floorf',75:'fmod',
   76:'fmodf',122:'pow',141:'sin',142:'sinf',145:'sqrt',146:'sqrtf',148:'tanf'},
 'libpthread': {1:'zero',7:'zero',12:'zero',21:'pthread_create',24:'zero',26:'zero',28:'zero',29:'zero',32:'zero',35:'zero',45:'zero'},
 'libstdcpp': {450:'ident',453:'ident',610:'dummy_typeinfo',986:'free',988:'free',990:'malloc',992:'malloc'},
 'scppnwdl': {3:'free',5:'malloc',7:'malloc'},
 'libz': {5:'crc32'},
 'ngiutil': {13:'zero',14:'zero',17:'zero'},
 'runtime': {9:'zero',10:'ngi_create',11:'ngi_time_us',12:'zero'},
 'ArenaEnv': {1:'zero',2:'zero'},
 'BBVdl': {1:'zero',3:'dlopen',4:'dlsym'},
}

# Whole functions replaced by ours (same arguments). With "wrap" the original
# stays callable as orig_<name>.
GAME_HOOKS = {
 0x1AC98:('app_tick',1), 0x25234:('screen_fill',0), 0x255F4:('nothing',0), 0x25AB0:('iris',0), 0x7B0E8:('clear',0),
 0x7A514:('projection',1), 0x9B680:('n3d_viewport',1), 0x9B900:('n3d_matrix_a',1), 0x9B88C:('n3d_matrix_b',1),
 0xD293C:('campos_a',1), 0x19C6C:('campos_b',1), 0xD2800:('campos_c',1), 0x2ECE8:('camera',1),
 0x3B8A4:('load_scene',1), 0x3E168:('menu',1),
 0x46A40:('levels_a',1), 0x555BC:('levels_b',1), 0x560C0:('levels_c',1),
 0x4F8DC:('string_get',1), 0x50D80:('string_format',1),
 0x286C0:('game_tick',1), 0x29D5C:('objects_tick',1), 0x2E3CC:('object_named',1), 0x2E42C:('object_named2',1), 0x2B594:('object_add',1),
}
GAME_CALLS = { 0x3C500:'load_wait', 0x3DB38:'sprite_stub', 0x59D68:'frame_end', 
               **{a:'open_files' for a in (0x33B94,0x69CA8,0x69D34,0x6A51C,0x6AC4C)},     # bl sites
               0x7B520:'camera_matrix', 0x7C7C4:'world_matrix' }
GAME_WORDS = { 0x59EEC: 500 }       # the 33333 us frame floor; the host paces frames
NR_TRIS = [0x82B24,0x81754,0x80720,0x7F880,0x7EB28,0x7DF6C,0x7CDF4,0x7BE60,0x7B2E4,0x7A948,0x7A084,0x796AC]

def load(path):
    d = open(path, 'rb').read()
    H = struct.unpack_from('<31I', d)
    code_size, data_size, bss = H[12], H[13], H[17]
    code_off, data_off, crel, drel = H[25], H[26], H[28], H[29]
    # header words: 0x30 code size, 0x34 data size, 0x44 bss, 0x64 code, 0x68 data, 0x70/0x74 relocs
    def rel(o):
        r = []
        if not o: return r
        size, _ = struct.unpack_from('<II', d, o); p = o + 8; end = p + size
        while p < end:
            page, bs = struct.unpack_from('<II', d, p)
            for i in range((bs - 8) // 2):
                e = struct.unpack_from('<H', d, p + 8 + i * 2)[0]
                if e: r.append((page + (e & 0xfff), e >> 12))
            p += bs
        return r
    return dict(code=d[code_off:code_off+code_size], data=d[data_off:data_off+data_size] if data_size else b'',
                bss=bss, crel=rel(crel), drel=rel(drel))

def emit(out, img, pre, imports, hooks, calls, words):
    code = img['code']; n = len(code) // 4
    w = list(struct.unpack_from('<%dI' % n, code)); tail = code[n*4:]
    s = {}
    def target(v):
        if CODE <= v <= CODE + len(code): return '%s_code+0x%x' % (pre, v - CODE)
        if DATA <= v <= DATA + len(img['data']) + img['bss']: return '%s_data+0x%x' % (pre, v - DATA)
        raise SystemExit('%s: relocation to %x' % (pre, v))
    for o, t in img['crel']:
        assert o % 4 == 0; s[o // 4] = '.word ' + target(w[o // 4])
    for a, dll, o in imports:
        o = int(o)
        if o > 65535: continue
        i = (int(a, 16) - CODE) // 4
        assert w[i] == o, (a, dll, o, hex(w[i]))
        s[i] = '.word bb_i_' + NAMES[dll][o]
    tramp = []
    for a, (name, wrap) in sorted(hooks.items()):
        i = (a - CODE) // 4
        assert i not in s and i + 1 not in s, hex(a)
        if wrap:
            for x in (w[i], w[i+1]):         # must not depend on where it runs
                assert (x >> 25) & 7 != 5 and ((x >> 16) & 15) != 15 or (x & 0x0fff0000) in (0x092d0000, 0x08bd0000), hex(a)
            tramp.append('.global orig_%s\norig_%s: .word 0x%x, 0x%x, 0xe51ff004, %s_code+0x%x' % (name, name, w[i], w[i+1], pre, a - CODE + 8))
        s[i] = '.word 0xe51ff004'; s[i+1] = '.word hook_' + name
    for a, name in calls.items():
        if not name: continue
        i = (a - CODE) // 4
        assert w[i] >> 24 in (0xeb, 0xfa), hex(a)     # bl, or blx to Thumb
        s[i] = 'bl hook_' + name
    for a, v in words.items(): w[(a - CODE) // 4] = v
    out.append('.section .text.%s_blob,"ax",%%progbits\n.arm\n.balign 16\n.global %s_code\n%s_code:' % (pre, pre, pre))
    run = []
    def flush():
        for k in range(0, len(run), 12): out.append('.word ' + ','.join('0x%x' % x for x in run[k:k+12]))
        run.clear()
    for i in range(n):
        if i in s: flush(); out.append(s[i])
        else: run.append(w[i])
    flush()
    if tail: out.append('.byte ' + ','.join(str(b) for b in tail))
    out.append('.balign 4\n' + '\n'.join(tramp))
    if img['data'] or img['bss']:
        d = img['data']; m = len(d) // 4; dw = list(struct.unpack_from('<%dI' % m, d))
        out.append('.data\n.balign 16\n.global %s_data\n%s_data:' % (pre, pre))
        r = {o // 4 for o, t in img['drel']}
        for i in range(m): out.append('.word ' + (target(dw[i]) if i in r else '0x%x' % dw[i]))
        if len(d) % 4: out.append('.byte ' + ','.join(str(b) for b in d[m*4:]))
        out.append('.space %d' % (img['bss'] + 16))

def main():
    src, dst = sys.argv[1:3]
    imp = lambda f: [l.split() for l in open(os.path.join(src, f)) if l.strip()]
    out = ['@ made by tools/convert.py, do not edit', '.syntax unified', '.arch armv6']
    emit(out, load(os.path.join(src, 'Bounce3D.exe')), 'bb', imp('game-imports.tsv'), GAME_HOOKS, GAME_CALLS, GAME_WORDS)
    nr = load(os.path.join(src, 'nrenderer-uncompressed.dll'))
    # one function takes them all: r0 renderer, r1 triangles, r2 count
    hooks = {a + CODE: ('nr_tris', 0) for a in NR_TRIS}
    emit(out, nr, 'nr', imp('nr-imports.tsv'), hooks, {}, {})
    open(dst, 'w').write('\n'.join(out) + '\n')

main()
