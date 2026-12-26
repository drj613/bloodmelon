#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run the checks from a source checkout, including the reference build.
set -euo pipefail
umask 077
export LC_ALL=C GIT_OPTIONAL_LOCKS=0

usage() {
    cat <<'HELP'
usage: tools/check.sh --melonds DIR [--test-roms DIR]
       [--rom FILE [--save FILE] [--input FILE] [--frames N]
        [--state FILE ...] [--states DIR ...]]

Build the emulator, the judge and the headless reference. Run the unit tests,
the command and session tests, the judge tests and a synthetic ROM comparison.
With clang and ld.lld, also check how saving a state affects the 3D display.
Use a clean melonDS Git checkout at 94f9bf5. Pass --test-roms for the hardware suite.
For a game, compare twice. Saving state every frame can affect picture reuse.
With --rom, supply at least one savestate. --states reads .mln files
in one directory, including those with an extra .gz extension.
The default is 600 frames with no buttons held.
The results and binaries go into a new directory under TMPDIR, or under
~/.cache/scratch/bloodmelon if TMPDIR is unset.
HELP
}

bad() { echo "check.sh: $*" >&2; usage >&2; exit 2; }
source_dir= test_roms= rom= save= input= frames=
states=()
declare -A given=()
while (($#)); do
    key=$1
    case $key in
        --help) [[ $# == 1 && ${#given[@]} == 0 ]] || bad "use --help on its own"; usage; exit 0 ;;
        --melonds|--test-roms|--states|--state|--rom|--save|--input|--frames) ;;
        *) bad "unknown option $key" ;;
    esac
    [[ $# -ge 2 && -n $2 && $2 != --* ]] || bad "$key needs a value"
    if [[ $key != --state && $key != --states && ${given[$key]+yes} ]]; then
        bad "$key may only be given once"
    fi
    given[$key]=1
    val=$2
    shift 2
    if [[ $key == --frames ]]; then
        [[ $val =~ ^[1-9][0-9]{0,8}$ || $val == 1000000000 ]] || bad "--frames expects 1 to 1000000000"
        frames=$val
        continue
    fi
    path=$(realpath -e -- "$val") || bad "cannot open $key $val"
    case $key in
        --melonds) [[ -f $path/src/FreeBIOS_Data.h ]] || bad "--melonds needs the source directory"; source_dir=$path ;;
        --test-roms) [[ -d $path ]] || bad "--test-roms needs a directory"; test_roms=$path ;;
        --states)
            shopt -s nullglob
            files=("$path"/*.mln{,.gz})
            shopt -u nullglob
            ((${#files[@]})) || bad "--states contains no raw or gzip-compressed .mln files"
            for file in "${files[@]}"; do
                [[ -f $file && -r $file ]] || bad "cannot read $file under --states"
                states+=("$file")
            done ;;
        *)
            [[ -f $path && -r $path ]] || bad "$key needs a readable file"
            case $key in
                --state) states+=("$path") ;;
                --rom) rom=$path ;;
                --save) save=$path ;;
                --input) input=$path ;;
            esac ;;
    esac
done
[[ $source_dir ]] || bad "--melonds is required"
if [[ $rom ]]; then
    ((${#states[@]})) || bad "--rom needs --state or --states"
elif [[ $save || $input || $frames ]] || ((${#states[@]})); then
    bad "--rom is required for a game comparison"
fi
[[ -e $source_dir/.git ]] || bad "--melonds needs a Git checkout at 94f9bf5"
revision=$(git -C "$source_dir" rev-parse HEAD) || bad "cannot identify the melonDS Git checkout"
[[ $revision == 94f9bf534cdd1e8f89232607241aef6ca9f23882 ]] || bad "--melonds needs revision 94f9bf5"
changes=$(git -C "$source_dir" status --porcelain -- CMakeLists.txt cmake src) || bad "cannot verify melonDS sources"
[[ -z $changes ]] || bad "--melonds needs unmodified sources"
frames=${frames:-600}
base=${TMPDIR:-$HOME/.cache/scratch/bloodmelon}
mkdir -p "$base"
out=$(mktemp -d "$(realpath "$base")"/check.XXXXXXXX)
echo "Results in $out"
trap 'echo "Check failed at line $LINENO. Results in $out" >&2' ERR
export TMPDIR="$out/tmp" BLOOD_NO_VERDICT_CACHE=1
mkdir "$TMPDIR"
cd "$(dirname "$0")/.."

echo "$revision" >"$out/melonds"
note=
if [[ -e .git ]]; then
    git rev-parse HEAD >"$out/source"
    git status --porcelain --untracked-files=all -- core tools >>"$out/source"
    if [[ $(wc -l <"$out/source") != 1 ]]; then note=" with local changes"; fi
else
    echo "Source archive, no Git metadata" >"$out/source"
    note=" on a source archive"
fi
# Record the inputs to compilation, including local edits in an unpacked archive.
find core tools -type f ! -path '*/.blood/*' -print0 | sort -z | xargs -0 sha256sum >"$out/source.sha256"
skips=()
failed=()
trap 'exit 130' INT
trap 'exit 143' TERM
finish() {
    local status=$?
    trap - EXIT
    if [[ -f $out/inputs.sha256 ]] && ! sha256sum --check --quiet "$out/inputs.sha256"; then
        echo "An input changed during the checks" >&2
        status=1
    fi
    if ((status)); then
        echo "Checks failed (exit $status). See $out" | tee -a "$out/status" >&2
    else
        local label=
        if ((${#skips[@]})); then label=". Skipped ${skips[*]}"; fi
        echo "Checks passed$note$label. See $out" | tee -a "$out/status"
    fi
    exit "$status"
}
trap finish EXIT
if [[ $rom ]]; then
    files=("$rom" "${states[@]}")
    if [[ $save ]]; then files+=("$save"); fi
    if [[ $input ]]; then files+=("$input"); fi
    sha256sum -- "${files[@]}" >"$out/inputs.sha256"
fi
blood --version | tee "$out/version"
# The reference uses __FILE__ in diagnostics. Keep the random build path out of its hash.
CXXFLAGS="${CXXFLAGS:+$CXXFLAGS }-ffile-prefix-map=\"$out/ref\"=." \
    cmake -S tools/refcore -B "$out/ref" -DMELONDS_SRC="$source_dir" -DREFCORE_HOOKS=ON
cmake --build "$out/ref" --target refcore --parallel 2
tools/testroms/freebios.sh "$source_dir" "$out/bios"
export BLOODMELON_REFCORE="$out/ref/refcore" BLOODMELON_BIN="$out/bloodmelon"
(
    cd tools/blood-check
    blood test
    blood build --release -o "$out/blood-check" .
)
"$out/blood-check" --strict core
(
    cd core/bloodmelon
    blood test
    blood build --release --lto thin -o "$BLOODMELON_BIN" .
    # Keep UNIX socket names short even for a long TMPDIR.
    tests=$PWD/test_program.py
    cd "$TMPDIR"
    TMPDIR=/proc/$BASHPID/cwd exec python3 -IB "$tests"
)
(cd core/judged && blood build --release --lto thin -o "$out/judged" .)
(cd tools/judge && blood build --release -o "$out/judge" .)
python3 -IBu tools/judge/tests/run.py "$out/judge"
sha256sum "$out"/{bloodmelon,judged,judge,bios/*.bin} "$BLOODMELON_REFCORE" >"$out/builds.sha256"
python3 -IBu tools/testroms/reuse/test_reuse.py
if command -v clang >/dev/null && command -v ld.lld >/dev/null; then
    echo "Checking 3D picture reuse with and without per-frame saves"
    if ! python3 -IBu tools/testroms/reuse/reuse.py --judge "$out/judge" --reference "$BLOODMELON_REFCORE" \
        --candidate "$out/judged" --bios "$out/bios" --out "$out/reuse"; then
        failed+=(reuse)
        echo "3D picture reuse check failed" | tee -a "$out/status" >&2
    fi
else
    skips+=(reuse)
    echo "3D picture reuse check skipped. It needs clang and ld.lld." | tee -a "$out/status"
fi
if [[ $test_roms ]]; then
    echo "Running the hardware suite"
    (cd core/nds && blood build --release --lto thin -o "$out/nds" .)
    sha256sum "$out/nds" >>"$out/builds.sha256"
    if ! tools/testroms/run.sh --emu "$out/nds" --bios "$out/bios" --roms "$test_roms" \
        --jobs 1 --out "$out/hardware.tsv"; then
        failed+=(hardware)
        echo "Hardware suite failed" | tee -a "$out/status" >&2
    fi
else
    skips+=(hardware)
    echo "Hardware suite skipped. Supply --test-roms DIR to include it." | tee -a "$out/status"
fi
if [[ $rom ]]; then
    game=(--rom "$rom")
    if [[ $save ]]; then game+=(--save "$save"); fi
    if ! python3 -IBu tools/judge/tests/adapter.py --ref "$BLOODMELON_REFCORE" --core "$out/judged" \
        --bios "$out/bios" "${game[@]}" --state "${states[0]}"; then
        failed+=(adapter)
        echo "Adapter check failed" | tee -a "$out/status" >&2
    fi
    if [[ $input ]]; then game+=(--input "$input"); fi
    game+=(--frames "$frames" --a "$BLOODMELON_REFCORE")
    # A long comparison may stop between states. Keep every completed report,
    # including mismatches, and leave an interrupted write under a separate name.
    compare_one() {
        local report=$1 status=0 expected=cpu,mainram,swram,wram7,itcm,dtcm,vram,palette,oam,io,fb,audio,audioraw,state,unsaved,events,insns
        shift
        local limit=$((frames > 900 ? frames : 900))
        if [[ $report == "$out"/without-state/* ]]; then expected=$columns; fi
        "$out/judge" compare "${game[@]}" --timeout-s "$limit" "$@" >"$report.part" || status=$?
        case $status in
            0|1|3) ;;
            *) exit "$status" ;;
        esac
        # The judge can exit 3 both for a reported failure and for a broken write.
        python3 -IB - "$report.part" "$status" "$frames" "$expected" <<'PYTHON' || exit 1
import json, sys
name, code, count, columns = sys.argv[1:]
with open(name, encoding="utf-8") as stream:
    row = json.load(stream)
verdict = {"0": "match", "1": "difference", "3": "failure"}[code]
if (row["tool"] != "judge compare" or row["protocol"] != 1 or row["verdict"] != verdict
        or row["frames_requested"] != int(count) or row["groups"] != columns.split(",")
        or (code == "0" and (row["frames_matched"] != int(count)
            or row["failure"] is not None or row["first_difference"] is not None))):
    sys.exit("Unexpected judge report in " + name)
PYTHON
        mv -- "$report.part" "$report" || exit 1
        return "$status"
    }

    echo "Repeating the reference on the first state"
    compare_one "$out/repeat.json" --b "$BLOODMELON_REFCORE" --self-match --state "${states[0]}"
    mkdir "$out/with-state" "$out/without-state"
    columns=cpu,mainram,swram,wram7,itcm,dtcm,vram,palette,oam,io,fb,audio,audioraw,unsaved,events,insns
    other=(--b "$out/judged" --b-arg --bios --b-arg "$out/bios")
    failures=0
    for i in "${!states[@]}"; do
        n=$((i+1))
        echo "State $n of ${#states[@]}, $frames frames per pass. ${states[i]}"
        compare_one "$out/with-state/$n.json" "${other[@]}" --state "${states[i]}" ||
            failures=$((failures + 1))
        compare_one "$out/without-state/$n.json" "${other[@]}" --state "${states[i]}" --columns "$columns" ||
            failures=$((failures + 1))
    done
    if ((failures)); then
        echo "$failures game comparisons failed. See the reports in $out" >&2
        exit 1
    fi
else
    skips+=(game)
    echo "Game comparisons skipped. Supply --rom and --state or --states to include them." | tee -a "$out/status"
fi
if ((${#failed[@]})); then
    echo "Failed checks in ${failed[*]}" >&2
    exit 1
fi
