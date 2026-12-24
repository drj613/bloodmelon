# Where the reference and the documentation disagree

For information. The port copies the reference, and so do the vectors.

Sources: the ARM Architecture Reference Manual (ARM ARM), the ARM946E-S Technical
Reference Manual, and GBATEK. "Reference" is the melonDS interpreter the vectors come
from (upstream `94f9bf5`). This list covers behaviour found while writing the generator;
it is not an audit of every instruction against the manuals.

## Data aborts (ARM9)

| Case | Documentation | Reference |
|---|---|---|
| Base register of an aborted load or store with writeback | Unchanged: the ARM946E-S uses the base restored abort model | Written back anyway |
| `LDM` with PC in the list that aborts | PC not loaded; the abort is taken | The loop continues and then jumps to what the last read returned (0 if that read aborted too), leaving the abort vector |
| `LDR`, `LDRB`, `SWP` that abort | Destination not updated | Destination written from a variable the read never filled |
| Permission check of `LDM`, `STM`, `PUSH`, `POP`, `LDRD`, `STRD` | Every access is checked | Only the first word is checked (`DataRead32S`, `DataWrite32S` do not check) |

## Prefetch aborts (ARM9)

| Case | Documentation | Reference |
|---|---|---|
| When it is taken | When the instruction at the address would execute | Immediately, inside the jump (`JumpTo`) |
| Sequential execution into a region without execute permission | Aborts | No abort: only jumps are checked |
| `BL`, `BLX` to such an address | `LR_abt` is the aborted address + 4 | `LR_abt` is then overwritten with the call's return address |

For `BX` and other jumps that do not write LR, `LR_abt` is target + 4, as documented.

## Exceptions

| Case | Documentation | Reference |
|---|---|---|
| `BKPT` (ARM and Thumb, ARM9) | Prefetch abort | Undefined-instruction exception |

## Block transfers

| Case | GBATEK | Reference |
|---|---|---|
| Empty register list | Base moves by `0x40`; ARM7 also transfers R15 | Nothing is transferred and the base does not move |
| ARM7 `STM` with writeback, base in the list but not first | Stores the final base | Stores the address of the slot it is writing |
| ARM7 Thumb `STMIA`, base in the list but not first | Stores the final base | Stores the original base |

## Loads and operands

| Case | Documentation | Reference |
|---|---|---|
| `EORS Rd, Rn, Rm, LSR #n` with odd `n` | Logical shift right | Runs as `ROR #n`: entry `0x03A` of the dispatch table (`ARM_InstrTable.h` 42) names the wrong handler. It is the only wrong data-processing entry |
| ARM7 `LDRH` from an odd address | Aligned halfword rotated right by 8 (GBATEK) | Aligned halfword, no rotation |
| ARM7 `LDRSH` from an odd address | Sign-extended byte at that address (GBATEK) | Sign-extended aligned halfword |
| Register-specified shift with R15 as `Rn` | PC + 12 (GBATEK; the ARM ARM says unpredictable) | PC + 8. `Rm` = R15 does read PC + 12 |

## Behaviour a port must copy that no manual defines

- `SMLAxy`, `SMLAWy`, `SMULxy`, `SMULWy`, `SMLALxy` on the ARM7: nothing happens and no
  cycles are charged. `LDRD` and `STRD` on the ARM7 do the same.
- Thumb `BLX` (register) on the ARM7: nothing happens.
- Multiplies that set flags on the ARM7 (`MUL`, `MLA`, the long forms and Thumb `MUL`)
  clear C.
- `MSR` always sets bit 4 of a written control byte.
- `LDRH`, `LDRSB`, `LDRSH` with R15 as destination write R15 without a jump.
