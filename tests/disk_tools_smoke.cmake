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

# ── A disk that boots a binary, and its refusals ─────────────────────────────
run(0 o "${DISK}" boot boot.dsk notes.txt --load 6000)
expect("${o}" "boots 18 bytes at \\$6000, entry \\$6000" "direct boot")
run(1 o "${DISK}" boot no.dsk notes.txt --load 0800)
expect("${o}" "between \\$0900 and \\$BFFF" "the load window is stated")
run(1 o "${DISK}" boot no.dsk notes.txt --load 6000 --entry 7000)
expect("${o}" "entry" "an entry outside the payload is refused")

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
refuse_source_output("${CPM}" cpm.dsk get NOTES.TXT ./cpm.dsk)
run(0 o "${CPM}" cpm.dsk get NOTES.TXT out/cpm-notes.txt)
file(READ "${WORK}/out/cpm-notes.txt" cpm_notes)
if(NOT cpm_notes STREQUAL original)
    message(FATAL_ERROR "CP/M text did not survive put + get: ${cpm_notes}")
endif()

message(STATUS "disk_tools_smoke: OK")
