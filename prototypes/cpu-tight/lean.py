# SPDX-License-Identifier: GPL-3.0-or-later
"""Line A: changes to the fetch-and-decode loop of ../cpu that make its fetch cheaper.
make.py applies them to the fastest exact variant, before it splits the code per CPU.

    al       an unconditional ARM instruction does not look the condition up
    window   main RAM sequential fetch is one compare and one load, with the two fetch
             costs worked out when a jump or a mapping change happens
    nopipe   NOT EXACT: the ARM9 reads the word it executes from main RAM and keeps no
             fetched words (wrong after a store into them). A probe for how much keeping
             them costs, to decide whether a lazy pipeline is worth building
"""


def al(tree):
    tree.sub("core.blood", "            if check_cond(c.cpsr, c.cur >> 28u32) {\n",
             "            if (c.cur >> 28u32) == 14u32 || check_cond(c.cpsr, c.cur >> 28u32) {\n", 2)


WINDOW = """
/// What the sequential fetch needs, from `code_kind`, `itcm_size` and the region's code time.
/// Call after any of them changes.
@overflow(wrap)
fn set_window(mut c: Cpu, m: Mem) {
    c.win_lo = if c.code_kind == 1u32 { m.itcm_size } else { 0xFFFF_FFFFu32 }
    let cc: i32 = c.region_code_cycles
    c.cc_seq = if cc == 0xFFi32 { 1i32 } else { cc }
    c.cc_line = if cc == 0xFFi32 { 3i32 } else { cc }
}
"""

WINTEST = """// SPDX-License-Identifier: GPL-3.0-or-later

/// `wintest SEED N`: random CP15 writes that move ITCM, its enable and the regions, with
/// the fetch window checked against what it was worked out from after each. No replay,
/// vector or program moves ITCM under running code, so only this sees a missing refresh.
namespace cpu;

@overflow(wrap)
pub fn wintest(seed: u64, count: u64) -> u8 needs { std.sys.Stdio } {
    let m: Mem = Mem {}
    m.open_bus = true
    init_timings(mut m)
    let c: Cpu = Cpu {}
    direct_boot_cp15(mut c, mut m)
    setup_code_mem(mut c, m, 0x0200_0000u32)
    set_window(mut c, m)
    let ids: [u32; 4] = [0x100u32, 0x911u32, 0x201u32, 0x600u32]
    let s: u64 = seed
    let moved: u64 = 0u64
    let last: u32 = c.win_lo
    for i in 0u64..count {
        s = s * 6364136223846793005u64 + 1442695040888963407u64
        let r: u32 = (s >> 32u32).to_u32()
        cp15_write(mut c, mut m, ids[(r & 3u32).to_u64()], (s >> 11u32).to_u32() | 0x1000u32)
        let lo: u32 = if c.code_kind == 1u32 { m.itcm_size } else { 0xFFFF_FFFFu32 }
        let cc: i32 = c.region_code_cycles
        let seq: i32 = if cc == 0xFFi32 { 1i32 } else { cc }
        let line: i32 = if cc == 0xFFi32 { 3i32 } else { cc }
        if c.win_lo != lo || c.cc_seq != seq || c.cc_line != line {
            std.sys.Stdio.eprintln("wintest: seed $seed: the fetch window is stale after write $i")
            return 1u8
        }
        if c.win_lo != last { moved += 1u64; last = c.win_lo }
    }
    std.sys.Stdio.eprintln("wintest: seed $seed: $count writes, the window moved $moved times, always current")
    0u8
}
"""

OLD_FETCH = """    if c.code_kind == 1u32 && addr >= m.itcm_size {
        let cc: i32 = c.region_code_cycles
        c.code_cycles = if cc == 0xFFi32 { if (addr & 0x1Fu32) == 0u32 { 3i32 } else { 1i32 } } else { cc }
        return std.bytes.load_u32_le(m.main, (addr & 0x3F_FFFCu32).to_u64())
    }
"""

NEW_FETCH = """    if addr >= c.win_lo {
        c.code_cycles = if (addr & 0x1Fu32) == 0u32 { c.cc_line } else { c.cc_seq }
        return std.bytes.load_u32_le(m.main, (addr & 0x3F_FFFCu32).to_u64())
    }
"""


def window(tree):
    tree.sub("core.blood", "    user_map: bool = false,",
             "    user_map: bool = false,\n    win_lo: u32 = 0xFFFF_FFFF,\n    cc_seq: i32 = 0,\n    cc_line: i32 = 0,")
    tree.sub("core.blood", OLD_FETCH, NEW_FETCH)
    # jump9: after the region's time and code memory are set, before the refill
    for old in ("        if newregion != oldregion { setup_code_mem(mut c, m, addr) }\n",):
        tree.sub("core.blood", old, old + "        set_window(mut c, m)\n", 2)
    tree.write("core.blood", tree.read("core.blood") + WINDOW)
    tree.sub("state.blood",
             "    c9.region_code_cycles = m.mt9[(c9.r[15u64] >> 12u32).to_u64() * 4u64].to_u32().to_i32()\n",
             "    c9.region_code_cycles = m.mt9[(c9.r[15u64] >> 12u32).to_u64() * 4u64].to_u32().to_i32()\n"
             "    set_window(mut c9, m)\n")
    tree.sub("vectors.blood", "        setup_code_mem(mut c9, m, address)\n",
             "        setup_code_mem(mut c9, m, address)\n        set_window(mut c9, m)\n")
    tree.write("wintest.blood", WINTEST)
    tree.sub("main.blood", '        let vectors: bool = args.len() == 2u64 && args[0u64] == "vectors"\n',
             """        if args.len() == 3u64 && args[0u64] == "wintest" {
            return wintest(std.num.parse_u64(args[1u64]) ?? 1u64, std.num.parse_u64(args[2u64]) ?? 0u64)
        }
        let vectors: bool = args.len() == 2u64 && args[0u64] == "vectors"
""")
    # CP15 can move the end of ITCM
    for old in ("            update_itcm(mut m)\n        },\n",):
        tree.sub("cp15.blood", old, "            update_itcm(mut m)\n            set_window(mut c, m)\n        },\n")
    tree.sub("cp15.blood", "            c.exc_base = if (val & 0x2000u32) != 0u32 { 0xFFFF_0000u32 } else { 0u32 }\n",
             "            c.exc_base = if (val & 0x2000u32) != 0u32 { 0xFFFF_0000u32 } else { 0u32 }\n"
             "            set_window(mut c, m)\n")


def nopipe(tree):
    tree.sub("core.blood", "            c.cur = c.next0\n            c.next0 = c.next1\n            let w: u32 = fetch9(mut c, mut m, c.r[15u64])\n            c.next1 = w\n",
             """            let at: u32 = c.r[15u64]
            if at >= c.win_lo {
                c.code_cycles = if (at & 0x1Fu32) == 0u32 { c.cc_line } else { c.cc_seq }
                c.cur = std.bytes.load_u32_le(m.main, ((at - 8u32) & 0x3F_FFFCu32).to_u64())
            } else {
                c.cur = c.next0
                c.next0 = c.next1
                c.next1 = fetch9(mut c, mut m, at)
            }
""")


STEPS = {f.__name__: f for f in (al, window, nopipe)}
