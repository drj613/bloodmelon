#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs the test ROMs on an emulator with the refcore interface and compares the
# results with expected.tsv. See README.md.
set -uo pipefail

usage() {
    echo "usage: run.sh --emu PROGRAM --roms DIR [--bios DIR] [--out FILE] [--jobs N] [--keep DIR]" >&2
    exit 2
}

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)

# Worker: one screen. Called through xargs as: run.sh --screen ROM SCREEN MENU_FRAME RESULT_FRAME ENTRY
if [[ ${1:-} == --screen ]]; then
    rom=$2 screen=$3 menu_frame=$4 frame=$5 entry=$6
    path=$(cat "$WORK/$rom.path")
    font=$(awk -F'\t' -v r="$rom" '$1 == r { print $4 }' "$here/roms.tsv")
    d=$WORK/$screen
    mkdir -p "$d/dump"
    # Which screen reader to use. The five GBE+ ROMs share one, as do both wrestlers.
    kind=$rom
    [[ $rom == gbe-* ]] && kind=gbe
    [[ $rom == arm7wrestler ]] && kind=armwrestler

    # A dump is several megabytes; only the screen text is kept.
    clean() { find "$d/dump" -maxdepth 1 -type f -delete; }
    # Dumps at frame $1 and writes the screen text to $2.
    grab() {
        clean
        timeout -k 5 120 "$EMU" dumpstate --rom "$path" ${BIOS:+--bios "$BIOS"} \
            --input "$here/inputs/$screen.txt" --at "$1" --dir "$d/dump" >/dev/null 2>"$d/emu.log" &&
        "$WORK/screentext" "$path" "$font" "$kind" "$d/dump/vram_a.bin" >"$2"
    }
    emit() { printf '%s\t%s\t%s\t%s\n' "$rom" "$screen" "$1" "$2" >>"$d/result.tsv"; }
    finish() { clean; exit 0; }

    : >"$d/result.tsv"
    if [[ $menu_frame != - ]]; then
        # From the menu check on, the script may only press and release A. Any other key
        # could move the cursor and run a different test under this entry's name.
        tail=$(awk -v m="$menu_frame" '{ sub(/#.*/, "") } NF && $1 + 0 >= m + 0 { $1 = ""; printf "%s", toupper($0) }' \
            "$here/inputs/$screen.txt")
        [[ $tail == " 0XFFE 0XFFF" ]] || { emit "$entry" BAD-INPUT; finish; }
        # The cursor line before the final A press shows which test is about to run.
        grab "$menu_frame" "$d/menu.txt" || { emit "$entry" ERROR; finish; }
        mark='^ >'
        [[ $kind == gbe ]] && mark='^\* '
        cursor=$(sed -n "s/$mark//p" "$d/menu.txt" | sed 's/ *$//' | head -n 1)
        [[ $cursor == "$entry" ]] || { emit "$entry" "WRONG-MENU($cursor)"; finish; }
    fi
    grab "$frame" "$d/screen.txt" || { emit "${entry/#-/(run)}" ERROR; finish; }

    # These screens only print values, so there is no verdict. The result is a digest of
    # the whole text: the values must be the recorded ones, and a blank, garbled or menu
    # screen cannot match.
    if [[ $screen == init-* || $screen == *-values ]]; then
        if grep -q '[^ ]' "$d/screen.txt" && ! grep -q '?' "$d/screen.txt"; then
            digest=$(sha256sum <"$d/screen.txt")
            emit "$entry" "VALUES ${digest:0:16}"
        else
            emit "$entry" NO-RESULT
        fi
    elif [[ $kind == gbe ]]; then
        # Row 0 is the page title. Each test is a row "NAME    PASS" or "NAME  FAIL n".
        awk -v rom="$rom" -v screen="$screen" 'BEGIN { OFS = "\t" }
            { sub(/ +$/, ""); sub(/^ +/, "") }
            NR == 1 { print rom, screen, "(title)", ($0 == "" ? "NO-RESULT" : $0); next }
            match($0, /  +(PASS|FAIL( [0-9A-Z]+)?)$/) {
                name = substr($0, 1, RSTART - 1); result = substr($0, RSTART); sub(/^ +/, "", result)
                print rom, screen, name, (result == "PASS" ? "OK" : result)
            }' "$d/screen.txt" >>"$d/result.tsv"
    elif [[ $rom == rockwrestler ]]; then
            # A result screen holds the verdict on line 1 and nothing else.
            line=$(sed -n '1s/ *$//p' "$d/screen.txt")
            sed 1d "$d/screen.txt" | grep -q '[^ ]' && line=''
            case $line in
                OK | FAIL\ * | TIMEOUT*) emit "$entry" "$line" ;;
                *) emit "$entry" NO-RESULT ;;
            esac
    else
        # Row 0 is the page title. Every other row with a verdict is one test:
        # NAME [addressing variant] OK | BAD [what was wrong]
        awk -v rom="$rom" -v screen="$screen" 'BEGIN { OFS = "\t" }
            { sub(/ +$/, "") }
            NR == 1 { sub(/^ +/, ""); print rom, screen, "(title)", ($0 == "" ? "NO-RESULT" : $0); next }
            {
                for (i = 2; i <= NF; i++) if ($i == "OK" || $i == "BAD") break
                if (i > NF) next
                name = $1
                for (j = 2; j < i; j++) name = name " " $j
                result = $i
                for (j = i + 1; j <= NF; j++) result = result " " $j
                # Font glyphs that stand for other characters.
                gsub(/&/, "+", name); gsub(/\047/, "-", name); gsub(/\\/, "#", name); gsub(/\)/, "!", name)
                if (++seen[name] > 1) name = name " #" seen[name]
                print rom, screen, name, result
            }' "$d/screen.txt" >>"$d/result.tsv"
    fi
    finish
fi

emu='' roms='' bios='' out='' jobs=2 keep=''
while (($#)); do
    (($# >= 2)) || usage
    case $1 in
        --emu) emu=$2 ;;
        --roms) roms=$2 ;;
        --bios) bios=$2 ;;
        --out) out=$2 ;;
        --jobs) jobs=$2 ;;
        --keep) keep=$2 ;;
        *) usage ;;
    esac
    shift 2
done
[[ -n $emu && -n $roms && $jobs =~ ^[1-9][0-9]*$ ]] || usage
emu=$(command -v -- "$emu") || { echo "run.sh: emulator not found" >&2; exit 2; }
[[ -d $roms ]] || { echo "run.sh: not a directory: $roms" >&2; exit 2; }
EMU=$(realpath -- "$emu")
BIOS=$bios
if [[ -n $bios ]]; then
    [[ -d $bios ]] || { echo "run.sh: not a directory: $bios" >&2; exit 2; }
    BIOS=$(realpath -- "$bios")
fi

# Work goes to a new directory, or to --keep DIR to look at the screen texts afterwards.
if [[ -n $keep ]]; then
    mkdir -p "$keep" || exit 2
    WORK=$(cd "$keep" && pwd)
else
    WORK=$(mktemp -d) || exit 2
    trap 'find "$WORK" -depth -delete' EXIT
fi
export WORK EMU BIOS
${CXX:-c++} -std=c++17 -O2 -o "$WORK/screentext" "$here/screentext.cpp" || exit 2

# Find each ROM under --roms by its sha256.
found=$(find -L "$roms" -type f -name '*.nds' -exec sha256sum {} + 2>/dev/null)
: >"$WORK/notrun.txt"
: >"$WORK/jobs.tsv"
while IFS=$'\t' read -r name file sha _; do
    [[ $name == \#* ]] && continue
    path=$(awk -v s="$sha" '$1 == s { sub(/^[^ ]+ +/, ""); print; exit }' <<<"$found")
    if [[ -z $path ]]; then
        reason="no file with sha256 $sha"
        [[ -n $(find -L "$roms" -type f -name "$file" 2>/dev/null) ]] && reason="$file has the wrong sha256"
        printf '%s\t%s\n' "$name" "$reason" >>"$WORK/notrun.txt"
        continue
    fi
    realpath -- "$path" >"$WORK/$name.path"
    awk -F'\t' -v r="$name" '$1 == r' "$here/screens.tsv" >>"$WORK/jobs.tsv"
done <"$here/roms.tsv"

# A screen's earlier result must not survive into this run (--keep reuses directories).
while IFS=$'\t' read -r _ screen _; do
    mkdir -p "$WORK/$screen" && : >"$WORK/$screen/result.tsv"
done <"$WORK/jobs.tsv"

tr '\t' '\n' <"$WORK/jobs.tsv" | tr '\n' '\0' |
    xargs -0 -r -n 5 -P "$jobs" "$here/run.sh" --screen

: >"$WORK/results.tsv"
while IFS=$'\t' read -r _ screen _; do
    cat "$WORK/$screen/result.tsv" >>"$WORK/results.tsv"
done <"$WORK/jobs.tsv"
if [[ -n $out ]]; then cp "$WORK/results.tsv" "$out" || exit 2; fi

# Compare with the recorded list. Entries of a ROM that did not run are not counted as anything.
awk -F'\t' '
    FILENAME == ARGV[1] { skip[$1] = $2; next }
    /^#/ { next }
    FILENAME == ARGV[2] {
        if ($1 in skip) notrun[$1]++
        else { k = $1 FS $2 FS $3; want[k] = $4; order[++n] = k }
        next
    }
    { k = $1 FS $2 FS $3; got[k] = $4; if (!(k in want)) extra[++m] = k }
    function show(k) { gsub(FS, " / ", k); return k }
    END {
        for (i = 1; i <= n; i++) {
            k = order[i]; w = want[k]; g = (k in got) ? got[k] : "MISSING"
            title = k ~ /\(title\)$/
            if (w ~ /^VALUES /) { if (g == w) values++ }
            else if (!title) {
                if (g == "OK") pass++
                else if (g ~ /^(FAIL|TIMEOUT|BAD( |$))/) fail++
                else other++
            }
            if (g != w) {
                diff++
                kind = (w == "OK" || title || w ~ /^VALUES /) ? "REGRESSION" : "DIFFERS"
                printf "%s\t%s: expected %s, got %s\n", kind, show(k), w, g
            }
        }
        for (i = 1; i <= m; i++) { diff++; printf "UNEXPECTED\t%s: %s\n", show(extra[i]), got[extra[i]] }
        for (r in skip) { printf "NOT RUN\t%s: %d recorded entries (%s)\n", r, notrun[r], skip[r]; missing++ }
        for (r in skip) total += notrun[r]
        printf "ran: %d pass, %d fail, %d without a result, %d value screens matched; %d differences from the recorded list; %d entries not run\n", pass, fail, other, values, diff, total
        exit diff ? 1 : missing ? 3 : 0
    }
' "$WORK/notrun.txt" "$here/expected.tsv" "$WORK/results.tsv"
