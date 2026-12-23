# disk_tools_smoke — the disk tools, end to end, as a user types them.
#
#   cmake -DTOOLS=<dir with pom2_disk, pom2_dos33, pom2_prodos, pom2_cpm> -DWORK=<scratch dir>
#         -P disk_tools_smoke.cmake
#
# The libraries have their own tests; what this pins is the part only a main()
# has — the arguments, the exit codes, the names `get` gives a file and `put`
# reads back, and that the tools agree with each other: a disk pom2_disk makes
# is one pom2_dos33 / pom2_prodos can fill, and a file one of them extracts is
# one it puts back unchanged. A CMake script rather than a shell one so it runs
# on Windows too.

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/out")

function(run expect_exit out_var)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${WORK}"
                    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT code EQUAL expect_exit)
        string(REPLACE ";" " " shown "${ARGN}")
        message(FATAL_ERROR "exit ${code}, expected ${expect_exit}: ${shown}\n${out}${err}")
    endif()
    set(${out_var} "${out}${err}" PARENT_SCOPE)
endfunction()

function(expect text pattern what)
    if(NOT text MATCHES "${pattern}")
        message(FATAL_ERROR "${what}: expected /${pattern}/ in:\n${text}")
    endif()
endfunction()

function(refuse_source_output tool image verb entry output)
    file(SHA256 "${WORK}/${image}" before)
    run(1 o "${tool}" "${image}" "${verb}" "${entry}" "${output}")
    expect("${o}" "output points to the source image" "refuse to overwrite the input disk")
    file(SHA256 "${WORK}/${image}" after)
    if(NOT before STREQUAL after)
        message(FATAL_ERROR "${image} was changed by ${verb}")
    endif()
endfunction()

set(DISK   "${TOOLS}/pom2_disk")
set(DOS    "${TOOLS}/pom2_dos33")
set(PRODOS "${TOOLS}/pom2_prodos")
set(CPM    "${TOOLS}/pom2_cpm")

file(WRITE "${WORK}/hello.bas" "10 PRINT \"HELLO\"\n20 FOR I=1 TO 3:PRINT I:NEXT\n30 END\n")
file(WRITE "${WORK}/notes.txt" "line one\nline two\n")
file(WRITE "${WORK}/bad.bas" "10 PRINT 1\n70000 PRINT 2\n")
file(WRITE "${WORK}/prog.txt" "10 PRINT 1\n")

# ── A formatted DOS 3.3 disk, filled by pom2_dos33 ───────────────────────────
run(0 o "${DISK}" new d.dsk --dos33)
# A host folder is no file: `put` used to replace the guest's file of that
# name with an empty one, exit 0.
file(MAKE_DIRECTORY "${WORK}/FOLDER")
file(SHA256 "${WORK}/d.dsk" _before)
run(1 o "${DOS}" d.dsk put FOLDER)
file(SHA256 "${WORK}/d.dsk" _after)
if(NOT _before STREQUAL _after)
    message(FATAL_ERROR "putting a folder changed the disk")
endif()
run(0 o "${DOS}" d.dsk ls)
expect("${o}" "528 sectors free" "an empty DOS 3.3 data disk")
run(0 o "${DOS}" d.dsk put hello.bas)
expect("${o}" "listing tokenized" "a typed listing is tokenized, and the tool says so")
run(0 o "${DOS}" d.dsk put notes.txt)
run(0 o "${DOS}" d.dsk ls)
expect("${o}" " A 002 HELLO" "the listing is an Applesoft file")
expect("${o}" " T 002 NOTES" "the text file is a text file")
refuse_source_output("${DOS}" d.dsk get NOTES ./d.dsk)
file(CREATE_LINK "${WORK}/d.dsk" "${WORK}/source-alias.dsk" RESULT alias_result)
if(alias_result STREQUAL "0")
    refuse_source_output("${DOS}" d.dsk list HELLO source-alias.dsk)
    file(REMOVE "${WORK}/source-alias.dsk")
endif()
run(0 o "${DOS}" d.dsk list HELLO)
expect("${o}" "20 FOR I=1 TO 3: PRINT I: NEXT" "the program lists back")
# The type -t gives decides the tokenizing, not the host name's: -t T on a
# listing stored the tokenized program as a T file, -t A on a .txt stored
# ASCII as an A program.
run(0 o "${DOS}" -t T d.dsk put hello.bas THELLO)
if(o MATCHES "tokenized")
    message(FATAL_ERROR "-t T must keep a listing as text:\n${o}")
endif()
run(0 o "${DOS}" -t A d.dsk put prog.txt APROG)
expect("${o}" "listing tokenized" "-t A tokenizes a .txt listing")
run(0 o "${DOS}" d.dsk ls)
expect("${o}" " T [0-9]+ THELLO" "-t T stores text")
expect("${o}" " A [0-9]+ APROG" "-t A stores an Applesoft program")
run(0 o "${DOS}" d.dsk list APROG)
expect("${o}" "10 PRINT 1" "the -t A program lists back")
# An A file is taken off as HELLO.bas (it was HELLO#FC0000), and goes back.
set(saved "${WORK}")
set(WORK "${WORK}/out")
run(0 o "${DOS}" ../d.dsk get HELLO)
expect("${o}" "HELLO\\.bas" "an A file is named HELLO.bas")
set(WORK "${saved}")
run(0 o "${DOS}" d.dsk put out/HELLO.bas)
run(0 o "${DOS}" d.dsk list HELLO)
expect("${o}" "20 FOR I=1 TO 3: PRINT I: NEXT" "the stored program goes back unchanged")
run(1 o "${DOS}" d.dsk put bad.bas)
expect("${o}" "line 2" "a listing that does not tokenize is refused, naming the line")
run(1 o "${DISK}" new d.dsk --dos33)
expect("${o}" "already exists" "an existing image is not replaced")
file(CREATE_LINK "missing.dsk" "${WORK}/dangling.dsk" SYMBOLIC RESULT link_result)
if(link_result STREQUAL "0")
    run(1 o "${DISK}" new dangling.dsk --dos33)
    expect("${o}" "already exists" "a dangling symlink occupies the destination")
    if(NOT IS_SYMLINK "${WORK}/dangling.dsk" OR EXISTS "${WORK}/missing.dsk")
        message(FATAL_ERROR "new changed the dangling symlink or created its target")
    endif()
endif()
run(0 o "${DISK}" new d.dsk --dos33 --volume 123 --force)
run(0 o "${DOS}" d.dsk ls)
expect("${o}" "DISK VOLUME 123" "--force replaces it, --volume is honoured")
# DOS compares the volume of the ADDRESS FIELD with the one asked for: D5 AA
# 96, then 123 in 4-and-4 (BF FB). It was 254 (FF FE) until 2026-12-23. A
# .nib holds all 560 fields on byte boundaries; in a .woz the 10-bit syncs
# shift them, and the hex text shows those on a byte or half-byte boundary.
foreach(container IN ITEMS nib woz)
    run(0 o "${DISK}" new v.${container} --dos33 --volume 123)
    file(READ "${WORK}/v.${container}" surface HEX)
    string(REGEX MATCHALL "d5aa96bffb" asked "${surface}")
    string(REGEX MATCHALL "d5aa96fffe" default "${surface}")
    list(LENGTH asked asked_count)
    list(LENGTH default default_count)
    if(asked_count EQUAL 0 OR NOT default_count EQUAL 0 OR
       (container STREQUAL "nib" AND NOT asked_count EQUAL 560))
        message(FATAL_ERROR "v.${container}: ${asked_count} address fields of volume 123, "
                            "${default_count} of volume 254")
    endif()
endforeach()

# A DOS 3.3 disk named .po: the catalog chain decides the order, not the
# extension, which used to lose catalog entries and write sectors to the
# wrong place (bug hunt 2026-11-07).
run(0 o "${DISK}" new m.dsk --dos33)
run(0 o "${DOS}" m.dsk put notes.txt)
configure_file("${WORK}/m.dsk" "${WORK}/m.po" COPYONLY)
run(0 o "${DOS}" m.po put hello.bas)
expect("${o}" "catalog is in DOS order" "a DOS-order disk under .po is read in DOS order")
configure_file("${WORK}/m.po" "${WORK}/m2.dsk" COPYONLY)
run(0 o "${DOS}" m2.dsk ls)
expect("${o}" " T 002 NOTES" "the file already there survives")
run(0 o "${DOS}" m2.dsk list HELLO)
expect("${o}" "20 FOR I=1 TO 3: PRINT I: NEXT" "the new file is where DOS will look for it")

# ── A formatted ProDOS volume, filled by pom2_prodos ─────────────────────────
run(0 o "${DISK}" new p.po --prodos --name WORK)
run(0 o "${PRODOS}" p.po ls)
expect("${o}" "/WORK" "the volume has its name")
expect("${o}" "BLOCKS FREE: 273 " "an empty 280-block volume")
run(0 o "${PRODOS}" p.po mkdir GAMES)
run(0 o "${PRODOS}" p.po put hello.bas GAMES/HELLO)
run(0 o "${PRODOS}" p.po put notes.txt)
refuse_source_output("${PRODOS}" p.po get NOTES ./p.po)
refuse_source_output("${PRODOS}" p.po list GAMES/HELLO ./p.po)
run(0 o "${PRODOS}" -t BIN -a 300 p.po put notes.txt PROG)
run(0 o "${PRODOS}" p.po ls)
expect("${o}" "GAMES +DIR" "the directory")
expect("${o}" "NOTES +TXT" "the text file")
expect("${o}" "PROG +BIN.*A=\\$0300" "-t and -a are honoured")
expect("${o}" "NOTES +TXT +[0-9]+ +[ 0-9][0-9]-[A-Z][A-Z][A-Z]-[0-9][0-9]"
       "a file put is dated (it read as no date)")
run(0 o "${PRODOS}" p.po ls GAMES)
expect("${o}" "HELLO +BAS.*A=\\$0801" "the program, at Applesoft's address")
run(0 o "${PRODOS}" p.po list GAMES/HELLO)
expect("${o}" "10 PRINT \"HELLO\"" "the program lists back")
# -t BAS tokenizes a .txt listing at $0801 (it stored ASCII at aux $0000).
run(0 o "${PRODOS}" -t BAS p.po put prog.txt BPROG)
expect("${o}" "listing tokenized" "-t BAS tokenizes a listing")
run(0 o "${PRODOS}" p.po ls)
expect("${o}" "BPROG +BAS.*A=\\$0801" "-t BAS gives Applesoft's address")

# get names the file after its type, and put reads the name back: the round
# trip is lossless, a BIN's address included.
set(saved "${WORK}")
set(WORK "${WORK}/out")
run(0 o "${PRODOS}" ../p.po get PROG)
expect("${o}" "PROG#060300" "a BIN with an address needs the tag")
run(0 o "${PRODOS}" ../p.po get NOTES)
expect("${o}" "NOTES.txt" "a text file needs only its extension")
run(0 o "${PRODOS}" ../p.po get GAMES/HELLO)
expect("${o}" "HELLO\\.bas" "a BAS file at Applesoft's address needs only its extension")
set(WORK "${saved}")
file(READ "${WORK}/out/NOTES.txt" back)
file(READ "${WORK}/notes.txt" original)
if(NOT back STREQUAL original)
    message(FATAL_ERROR "a text file did not survive put + get:\n${back}")
endif()
run(0 o "${PRODOS}" p.po rm PROG)
run(0 o "${PRODOS}" p.po put "out/PROG#060300")
run(0 o "${PRODOS}" p.po ls)
expect("${o}" "PROG +BIN.*A=\\$0300" "the tag restored the type and the address")
# ...and HELLO.bas comes back at $0801, not $0000.
run(0 o "${PRODOS}" p.po rm GAMES/HELLO)
run(0 o "${PRODOS}" p.po put out/HELLO.bas GAMES/HELLO)
run(0 o "${PRODOS}" p.po ls GAMES)
expect("${o}" "HELLO +BAS.*A=\\$0801" "a BAS file's aux survives get + put")

run(1 o "${PRODOS}" p.po rm GAMES)
expect("${o}" "not empty" "a directory with files in it is not removed")
run(0 o "${PRODOS}" p.po rm GAMES/HELLO)
run(0 o "${PRODOS}" p.po rm GAMES)

# The same volume in a DOS-ordered .dsk, and a 32 MB one.
run(0 o "${DISK}" new pd.dsk --prodos)
run(0 o "${PRODOS}" pd.dsk put notes.txt)
run(0 o "${PRODOS}" pd.dsk ls)
expect("${o}" "NOTES +TXT" "a ProDOS volume in a DOS-ordered .dsk")
run(0 o "${DISK}" new big.hdv --prodos --blocks 65535 --name BIG)
run(0 o "${PRODOS}" big.hdv ls)
expect("${o}" "TOTAL BLOCKS: 65535" "a 32 MB volume")
run(1 o "${DISK}" new odd.dsk --prodos --blocks 1600)
expect("${o}" "not a 5.25" "an 800 KB volume is not a .dsk")
run(1 o "${DISK}" new ambiguous.po --dos33 --prodos)
expect("${o}" "choose only one" "conflicting formats are refused")
run(1 o "${DISK}" new dos-blocks.dsk --dos33 --blocks 280)
expect("${o}" "require --prodos" "--blocks is not silently discarded for DOS")
run(1 o "${DISK}" new prodos-volume.po --prodos --volume 123)
expect("${o}" "requires --dos33" "--volume is not silently discarded for ProDOS")
run(1 o "${DISK}" new blank-name.po --unformatted --name WORK)
expect("${o}" "require --prodos" "an unformatted disk cannot be named")

# ── A disk that boots a binary, and its refusals ─────────────────────────────
run(0 o "${DISK}" boot boot.dsk notes.txt --load 6000)
expect("${o}" "boots 18 bytes at \\$6000, entry \\$6000" "direct boot")
run(1 o "${DISK}" boot no.dsk notes.txt --load 0800)
expect("${o}" "between \\$0900 and \\$BFFF" "the load window is stated")
run(1 o "${DISK}" boot no.dsk notes.txt --load 6000 --entry 7000)
expect("${o}" "entry" "an entry outside the payload is refused")
file(WRITE "${WORK}/source.dsk" "raw boot payload")
file(SHA256 "${WORK}/source.dsk" before)
run(1 o "${DISK}" boot ./source.dsk source.dsk --force)
expect("${o}" "input binary" "--force cannot overwrite the boot payload")
file(CREATE_LINK "${WORK}/source.dsk" "${WORK}/source-alias-boot.dsk" RESULT boot_alias)
if(boot_alias STREQUAL "0")
    run(1 o "${DISK}" boot source-alias-boot.dsk source.dsk --force)
    expect("${o}" "input binary" "--force also refuses a hard link to the payload")
endif()
file(SHA256 "${WORK}/source.dsk" after)
if(NOT before STREQUAL after)
    message(FATAL_ERROR "boot changed its input binary")
endif()

# ── WOZ: made, inspected, damaged, recovered ─────────────────────────────────
run(0 o "${DISK}" new w.woz --dos33)
run(0 o "${DISK}" info w.woz)
expect("${o}" "35 track\\(s\\) verify in full, 0 do not, 0 unmapped" "a sound WOZ")
run(1 o "${DISK}" recover w.woz w.woz)
expect("${o}" "COPY" "recover never writes over the damaged file")
run(1 o "${DISK}" recover w.woz ./w.woz --force)
expect("${o}" "COPY" "the same file under another spelling is still the evidence")
run(0 o "${DISK}" recover w.woz copy.woz)
run(1 o "${DISK}" info notes.txt)
expect("${o}" "not a WOZ" "info on something else")
run(1 o "${DISK}" new raw.woz --unformatted)

# CP/M treats a floppy filled with $E5 as an empty formatted disk.
string(ASCII 229 erased_byte)
string(REPEAT "${erased_byte}" 143360 erased_disk)
file(WRITE "${WORK}/cpm.dsk" "${erased_disk}")
run(0 o "${CPM}" cpm.dsk put notes.txt NOTES.TXT)
run(0 o "${CPM}" -u 3 cpm.dsk put notes.txt OTHER.TXT)
run(0 o "${DISK}" inspect cpm.dsk)
expect("${o}" "0/NOTES[.]TXT" "Disk contents CP/M user 0")
expect("${o}" "3/OTHER[.]TXT" "Disk contents CP/M user 3")
run(0 o "${DISK}" extract cpm.dsk 3/OTHER.TXT catalog-cpm.bin)
file(SIZE "${WORK}/catalog-cpm.bin" record_size)
if(NOT record_size EQUAL 128)
    message(FATAL_ERROR "CP/M disk catalog must extract the complete record")
endif()
run(0 o "${CPM}" -u 3 cpm.dsk ls)
expect("${o}" "OTHER[.]TXT" "selected CP/M user")
if(o MATCHES "NOTES[.]TXT")
    message(FATAL_ERROR "CP/M ls -u 3 also listed user 0")
endif()
run(0 o "${CPM}" cpm.dsk ls)
expect("${o}" "NOTES[.]TXT" "default listing includes user 0")
expect("${o}" "OTHER[.]TXT" "default listing includes user 3")
execute_process(COMMAND "${CPM}" -u "" cpm.dsk ls WORKING_DIRECTORY "${WORK}"
                RESULT_VARIABLE empty_user OUTPUT_QUIET ERROR_QUIET)
if(NOT empty_user EQUAL 1)
    message(FATAL_ERROR "empty CP/M user accepted")
endif()
refuse_source_output("${CPM}" cpm.dsk get NOTES.TXT ./cpm.dsk)
run(0 o "${CPM}" cpm.dsk get NOTES.TXT out/cpm-notes.txt)
file(READ "${WORK}/out/cpm-notes.txt" cpm_notes)
if(NOT cpm_notes STREQUAL original)
    message(FATAL_ERROR "CP/M text did not survive put + get: ${cpm_notes}")
endif()

# A directory entry may name a path: `get` without HOSTFILE refuses it, before
# it looks the name up (no entry here holds one: CMake cannot write the zero
# bytes of a patched directory). With HOSTFILE the name is only looked up.
run(1 o "${CPM}" cpm.dsk get ../ESCAP.TXT)
expect("${o}" "path separator" "a CP/M name that is a path is refused")
run(1 o "${CPM}" cpm.dsk get ../ESCAP.TXT out/escap.txt)
if(o MATCHES "path separator" OR EXISTS "${WORK}/out/escap.txt")
    message(FATAL_ERROR "an explicit HOSTFILE is the user's own path: ${o}")
endif()

# Read-only library/CLI inventory and exact byte comparison (same file size).
run(0 o "${DISK}" new compare-a.po --prodos --name BEFORE)
run(0 o "${PRODOS}" compare-a.po mkdir LEVEL)
file(WRITE "${WORK}/one.bin" "abc")
file(WRITE "${WORK}/two.bin" "abd")
run(0 o "${PRODOS}" -t BIN compare-a.po put one.bin LEVEL/FILE)
run(0 o "${PRODOS}" -t BIN compare-a.po put one.bin REMOVED)
configure_file("${WORK}/compare-a.po" "${WORK}/compare-b.po" COPYONLY)
run(0 o "${PRODOS}" -t BIN compare-b.po put two.bin LEVEL/FILE)
run(0 o "${PRODOS}" compare-b.po rm REMOVED)
run(0 o "${PRODOS}" -t BIN compare-b.po put one.bin ADDED)
run(0 o "${DISK}" inspect compare-a.po)
expect("${o}" "LEVEL/FILE" "catalog includes nested files")
configure_file("${WORK}/compare-a.po" "${WORK}/not-a-container.2img" COPYONLY)
run(1 o "${DISK}" inspect not-a-container.2img)
expect("${o}" "Missing 2IMG header" "raw ProDOS blocks are not a 2IMG container")
file(SHA256 "${WORK}/not-a-container.2img" before)
run(1 o "${PRODOS}" not-a-container.2img put one.bin UNWANTED)
expect("${o}" "Missing 2IMG header" "ProDOS put also refuses a raw image named .2img")
file(SHA256 "${WORK}/not-a-container.2img" after)
if(NOT before STREQUAL after)
    message(FATAL_ERROR "ProDOS put modified the invalid container")
endif()
run(0 o "${DISK}" compare compare-a.po compare-b.po)
expect("${o}" "[+] ADDED" "comparison finds an added file")
expect("${o}" "[-] REMOVED" "comparison finds a removed file")
expect("${o}" "~ LEVEL/FILE" "comparison detects an equal-size change")
run(0 o "${DISK}" extract compare-b.po LEVEL/FILE extracted.bin)
file(READ "${WORK}/extracted.bin" extracted)
if(NOT extracted STREQUAL "abd")
    message(FATAL_ERROR "extraction payload did not round-trip")
endif()
run(1 o "${DISK}" extract compare-b.po LEVEL/FILE extracted.bin)
run(0 o "${DISK}" inspect m2.dsk)
expect("${o}" "NOTES" "catalog recognises DOS 3.3")
configure_file("${WORK}/m2.dsk" "${WORK}/not-a-container.2mg" COPYONLY)
run(1 o "${DISK}" inspect not-a-container.2mg)
expect("${o}" "Missing 2IMG header" "raw DOS sectors are not a 2IMG container")
run(0 o "${DISK}" compare m.dsk m2.dsk)
expect("${o}" "[+] HELLO" "comparison recognises DOS 3.3")

# Every DOS read must resolve the name and the type from the same entry.
run(0 o "${DOS}" m2.dsk get NOTES reference.txt)
run(0 o "${DOS}" m2.dsk get "notes " padded.txt)
file(SHA256 "${WORK}/reference.txt" reference_text)
file(SHA256 "${WORK}/padded.txt" padded_text)
if(NOT reference_text STREQUAL padded_text)
    message(FATAL_ERROR "padded DOS text name changed the exported payload")
endif()
run(0 o "${DOS}" m2.dsk list "hello ")
expect("${o}" "20 FOR I=1 TO 3" "padded BASIC name lists correctly")
run(0 o "${DISK}" extract m2.dsk HELLO reference.bas)
file(SHA256 "${WORK}/reference.bas" reference_program)
foreach(name IN ITEMS hello HeLlO)
    run(0 o "${DISK}" extract m2.dsk "${name}" extracted.bas)
    file(SHA256 "${WORK}/extracted.bas" extracted_program)
    if(NOT reference_program STREQUAL extracted_program)
        message(FATAL_ERROR "DOS catalog extraction changed the BASIC payload")
    endif()
    file(REMOVE "${WORK}/extracted.bas")
endforeach()

# Literal host names on both sides of a transfer, including a help switch
# which previously returned success without creating the requested file.
function(literal_transfer tool image source destination)
    file(WRITE "${WORK}/${source}" "literal operand\n")
    run(0 o "${tool}" ${ARGN} "${image}" put -- "${source}" ODD.TXT)
    run(0 o "${tool}" "${image}" get ODD.TXT -- "${destination}")
    file(READ "${WORK}/${destination}" actual)
    if(NOT actual STREQUAL "literal operand\n")
        message(FATAL_ERROR "${tool} failed to transfer a literal file name")
    endif()

    # With a zero-byte per-process limit, a small buffered write may succeed
    # until close. Ignore SIGXFSZ so the CLI itself must report the error.
    if(UNIX)
        run(1 o sh -c "ulimit -f 0 && trap '' XFSZ && exec \"$@\"" sh
            "${tool}" "${image}" get ODD.TXT limited-output)
        expect("${o}" "write failed" "a failed output flush must be reported")
    endif()
endfunction()
literal_transfer("${DOS}" d.dsk --help --raw -t T)
literal_transfer("${PRODOS}" p.po -a --no-tokenize -t TXT)
literal_transfer("${CPM}" cpm.dsk --text --binary --text)

file(SHA256 "${WORK}/d.dsk" before)
execute_process(COMMAND "${DOS}" -a "" d.dsk put notes.txt BADADDR
                WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE code ERROR_VARIABLE err)
file(SHA256 "${WORK}/d.dsk" after)
if(NOT code EQUAL 1 OR NOT err MATCHES "hex address" OR NOT before STREQUAL after)
    message(FATAL_ERROR "empty DOS load address must fail before editing the image")
endif()

# ── Two tools on one disk, a full disk under `get`, and pipes (2026-12-23) ──
# Started together, both `put` read the disk, both replaced it, both said 0,
# and one file was gone: the second now waits (MediaCommitLock).
if(UNIX)
    file(WRITE "${WORK}/six.sh" [=[
p=
for i in 1 2 3 4 5 6; do
    "$1" "$2" put notes.txt TW$i.TXT & p="$p $!"
done
for q in $p; do wait $q || exit 1; done
]=])
    file(WRITE "${WORK}/redirect.sh" [=[
{ echo before; "$1" "$2" get PIPED.TXT "$3" && echo after; } > redir.txt
]=])
    file(WRITE "${WORK}/closed.sh" [=[
chmod 555 closed
"$1" "$2" get TW1.TXT closed/mine.txt
r=$?
chmod 755 closed
exit $r
]=])
    foreach(kind IN ITEMS dos prodos cpm)
        if(kind STREQUAL "dos")
            set(tool "${DOS}")
            run(0 o "${DISK}" new both-dos.dsk --dos33)
        elseif(kind STREQUAL "prodos")
            set(tool "${PRODOS}")
            run(0 o "${DISK}" new both-prodos.po --prodos)
        else()
            set(tool "${CPM}")
            configure_file("${WORK}/cpm.dsk" "${WORK}/both-cpm.dsk" COPYONLY)
        endif()
        file(GLOB image RELATIVE "${WORK}" "${WORK}/both-${kind}.*")
        run(0 o sh "${WORK}/six.sh" "${tool}" "${image}")
        run(0 o "${tool}" "${image}" ls)
        foreach(i RANGE 1 6)
            expect("${o}" "TW${i}" "${kind}: six put at once keep six files")
        endforeach()
        # The user's file stays whole when the disk fills, with nothing beside it.
        file(WRITE "${WORK}/mine.txt" "the user's own file\n")
        run(1 o sh -c "ulimit -f 0 && trap '' XFSZ && exec \"$@\"" sh
            "${tool}" "${image}" get TW1.TXT mine.txt)
        file(READ "${WORK}/mine.txt" left)
        if(NOT left STREQUAL "the user's own file\n")
            message(FATAL_ERROR "${kind}: a get that failed changed the user's file: '${left}'")
        endif()
        file(GLOB strays "${WORK}/mine.txt?*" "${WORK}/.mine*")
        if(strays)
            message(FATAL_ERROR "${kind}: a get that failed left ${strays}")
        endif()
        run(0 o "${tool}" "${image}" get TW1.TXT mine.txt)
        file(READ "${WORK}/mine.txt" left)
        expect("${left}" "line one" "${kind}: get replaces a file")
        # Neither a pipe nor /dev/stdout can be renamed over.
        run(0 o sh -c "cat notes.txt | \"$1\" \"$2\" put /dev/stdin PIPED.TXT" sh "${tool}" "${image}")
        run(0 o sh -c "\"$1\" \"$2\" get PIPED.TXT /dev/stdout | cat" sh "${tool}" "${image}")
        expect("${o}" "line one.*line two" "${kind}: in and out through a pipe")
        # Redirected to a file, by its name or a link to it: between two other
        # writers, whose lines must stay.
        file(CREATE_LINK /dev/stdout "${WORK}/out-link" SYMBOLIC)
        foreach(out IN ITEMS /dev/stdout out-link)
            run(0 o sh "${WORK}/redirect.sh" "${tool}" "${image}" ${out})
            file(READ "${WORK}/redir.txt" left)
            expect("${left}" "before.*line one.*line two.*after" "${kind}: get ${out} into a redirect")
        endforeach()
        # The user's own file in a folder that takes no new one.
        file(MAKE_DIRECTORY "${WORK}/closed")
        file(WRITE "${WORK}/closed/mine.txt" "old\n")
        run(0 o sh "${WORK}/closed.sh" "${tool}" "${image}")
        file(READ "${WORK}/closed/mine.txt" left)
        expect("${left}" "line one" "${kind}: get writes in a folder closed to new files")
    endforeach()
endif()

message(STATUS "disk_tools_smoke: OK")
