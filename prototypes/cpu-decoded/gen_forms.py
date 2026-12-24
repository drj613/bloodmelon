#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes forms.blood: which decode indexes have a handler of their own in exec.blood.

The indexes are read from the reference package's decode.blood, so melonDS's table,
quirks included, decides. 0 means: run the reference handler.
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

# handler name -> form; the numbers are matched by `decode_arm`/`decode_thumb` in exec.blood
ARM = {}
for op in ("mov", "mvn", "add", "sub", "rsb", "and", "orr", "eor", "bic"):
    ARM[f"a_{op}_imm"] = f"F_{op.upper()}_I"
for op in ("cmp", "cmn", "tst"):
    ARM[f"a_{op}_imm"] = f"F_{op.upper()}_I"
for op in ("add", "sub", "and", "mov"):
    ARM[f"a_{op}_imm_s"] = f"F_{op.upper()}S_I"
for op in ("mov", "mvn", "add", "sub", "rsb", "and", "orr", "eor", "bic"):
    ARM[f"a_{op}_reg_lsl_imm"] = f"F_{op.upper()}_L"
for op in ("mov", "and", "orr", "eor", "bic", "mvn", "add", "sub", "adc"):
    ARM[f"a_{op}_reg_lsl_imm_s"] = f"F_{op.upper()}S_L"
ARM["a_cmp_reg_lsl_imm"] = "F_CMP_L"
ARM["a_tst_reg_lsl_imm"] = "F_TSTS_L"
ARM["a_mov_reg_lsr_imm"] = "F_MOV_R"
ARM["a_mov_reg_asr_imm"] = "F_MOV_A"
ARM["a_mov_reg_lsr_imm_s"] = "F_MOVS_R"
ARM["a_mov_reg_asr_imm_s"] = "F_MOVS_A"
for k in ("ldr", "str", "ldrb", "strb", "ldrh", "strh", "ldrsb", "ldrsh"):
    ARM[f"a_{k}_imm"] = f"F_{k.upper()}"
    ARM[f"a_{k}_reg_lsl"] = f"F_{k.upper()}_R"
ARM["a_ldr_post_imm"] = "F_LDR_P"
ARM["a_str_post_imm"] = "F_STR_P"
for k in ("ldrh", "strh", "ldrsb", "ldrsh"):
    del ARM[f"a_{k}_reg_lsl"]
    ARM[f"a_{k}_reg"] = f"F_{k.upper()}_RH"
ARM.update({"a_b": "F_B", "a_bl": "F_BL", "a_bx": "F_BX", "a_blx_reg": "F_BLX_REG"})

THUMB = {
    "t_lsl_imm": "F_T_LSL", "t_lsr_imm": "F_T_LSR", "t_asr_imm": "F_T_ASR",
    "t_add_reg_": "F_T_ADD3", "t_sub_reg_": "F_T_SUB3", "t_add_imm_": "F_T_ADDI3",
    "t_sub_imm_": "F_T_SUBI3", "t_mov_imm": "F_T_MOVI", "t_cmp_imm": "F_T_CMPI",
    "t_add_imm": "F_T_ADDI", "t_sub_imm": "F_T_SUBI",
    "t_and_reg": "F_T_AND", "t_eor_reg": "F_T_EOR", "t_orr_reg": "F_T_ORR", "t_bic_reg": "F_T_BIC",
    "t_mvn_reg": "F_T_MVN", "t_tst_reg": "F_T_TST", "t_cmp_reg": "F_T_CMP",
    "t_add_hireg": "F_T_ADDH", "t_cmp_hireg": "F_T_CMPH", "t_mov_hireg": "F_T_MOVH",
    "t_bx": "F_T_BX", "t_ldr_pcrel": "F_T_LIT",
    "t_str_reg": "F_T_STR_R", "t_strb_reg": "F_T_STRB_R", "t_ldr_reg": "F_T_LDR_R",
    "t_ldrb_reg": "F_T_LDRB_R", "t_strh_reg": "F_T_STRH_R", "t_ldrsb_reg": "F_T_LDRSB_R",
    "t_ldrh_reg": "F_T_LDRH_R", "t_ldrsh_reg": "F_T_LDRSH_R",
    "t_str_imm": "F_T_STR", "t_ldr_imm": "F_T_LDR", "t_strb_imm": "F_T_STRB", "t_ldrb_imm": "F_T_LDRB",
    "t_strh_imm": "F_T_STRH", "t_ldrh_imm": "F_T_LDRH",
    "t_str_sprel": "F_T_STRSP", "t_ldr_sprel": "F_T_LDRSP",
    "t_add_pcrel": "F_T_ADR", "t_add_sprel": "F_T_ADDSPR", "t_add_sp": "F_T_ADDSP",
    "t_bcond": "F_T_BCOND", "t_b": "F_T_B", "t_bl_long_1": "F_T_BL1",
}


def table(decode, fn):
    start = decode.index(f"pub fn {fn}(")
    end = decode.find("\npub fn ", start + 1)
    body = decode[start:end if end > 0 else len(decode)]
    return {int(i): n for i, n in re.findall(r"(\d+)u32 => (\w+)\(mut c, mut m\)", body)}


def emit(name, mask, entries, forms):
    by_form = {}
    for index, handler in sorted(entries.items()):
        if handler in forms:
            by_form.setdefault(forms[handler], []).append(index)
    out = [f"pub fn {name}(index: u32) -> u32 {{", f"    match index & {mask}u32 {{"]
    for form, indexes in sorted(by_form.items()):
        for k in range(0, len(indexes), 8):
            out.append("        " + " | ".join(f"{i}u32" for i in indexes[k:k + 8]) + f" => {form},")
    out += ["        _ => 0u32,", "    }", "}"]
    return "\n".join(out) + "\n"


def forms_text(decode_path):
    decode = open(decode_path).read()
    arm, thumb = table(decode, "run_arm"), table(decode, "run_thumb")
    for forms, entries in ((ARM, arm), (THUMB, thumb)):
        missing = sorted(set(forms) - set(entries.values()))
        assert not missing, f"not in decode.blood: {missing}"
    names = sorted(set(ARM.values()) | set(THUMB.values()))
    head = ("// SPDX-License-Identifier: GPL-3.0-or-later\n"
            "// Written by gen_forms.py from the reference decode.blood; do not edit.\n\n"
            "/// Which decode indexes have a handler of their own.\nnamespace cpu;\n\n")
    consts = "".join(f"pub const {n}: u32 = {i + 1}\n" for i, n in enumerate(names))
    return head + consts + "\n" + emit("arm_form", 4095, arm, ARM) + "\n" + emit("thumb_form", 1023, thumb, THUMB)


if __name__ == "__main__":
    text = forms_text(os.path.join(HERE, "..", "cpu", "decode.blood"))
    sys.stdout.write(text)
