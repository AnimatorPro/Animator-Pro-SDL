# Automated companion to poco/test/GLOBAL_STATE_INVENTORY.md.
#
# The inventory's original check was a text scan for named declarations, which
# only catches state someone already knew about and cannot see a function-local
# static at all.  This test asks the linker instead: every object in the
# embeddable core that landed in a writable section is mutable file-scope state,
# whatever it is called and wherever it was declared.  A new global therefore
# fails the test on the commit that introduces it, not on the next audit.
#
# Symbols still listed in POCO_KNOWN_MUTABLE are the inventory's documented
# residue.  Adding a name here is a deliberate act: record the reason in
# GLOBAL_STATE_INVENTORY.md at the same time.

if(NOT DEFINED POCO_CORE_LIBRARY OR "${POCO_CORE_LIBRARY}" STREQUAL "")
    message(FATAL_ERROR "POCO_CORE_LIBRARY must name the built poco core library")
endif()

if(NOT EXISTS "${POCO_CORE_LIBRARY}")
    message(FATAL_ERROR "Missing poco core library: ${POCO_CORE_LIBRARY}")
endif()

if(APPLE)
    find_program(SYMBOL_TOOL nm)
else()
    find_program(SYMBOL_TOOL objdump)
endif()
if(NOT SYMBOL_TOOL)
    message(FATAL_ERROR "nm (macOS) or objdump (elsewhere) is required to audit poco's mutable globals")
endif()

# Documented residual mutable globals.  Each entry is explained in
# GLOBAL_STATE_INVENTORY.md under "Known residue".
set(POCO_KNOWN_MUTABLE
    # One-shot derivations of the const Lib_proto tables into PocoBinding form.
    # Two VMs running in sequence on one thread do share these, and the second
    # one does observe what the first one wrote - but every write stores a value
    # computed from read-only data, so the cache the second VM inherits is
    # identical to the one it would have built itself.  No per-VM state reaches
    # them.  See "Known residue" in GLOBAL_STATE_INVENTORY.md for the drain that
    # would remove them outright.
    poco_standard_file_library.bindings
    poco_standard_file_library.initialized
    poco_standard_file_library.library
    poco_standard_memory_library.bindings
    poco_standard_memory_library.initialized
    poco_standard_path_library.bindings
    poco_standard_path_library.initialized
    poco_standard_string_library.bindings
    poco_standard_string_library.initialized
)

if(APPLE)
    # 'nm -m' names the segment and section, which is the only way to tell a
    # const table holding pointers (__DATA,__const - read-only after the
    # dynamic linker finishes) from real mutable data (__DATA,__data).  Plain
    # 'nm' reports both as 'S'/'D'.
    set(SYMBOL_ARGS -m)
    set(WRITABLE_PATTERN "^[0-9a-fA-F]+ \\(__DATA,__(data|bss|common)\\) [^ ]+ (.+)$")
    set(SYMBOL_MATCH_INDEX 2)
else()
    # ELF, from 'objdump -t': GNU nm shows a const table of pointers
    # (.data.rel.ro) as 'd', like real data, so the section names are read
    # instead.  .data, .data.rel, .data.rel.local, .bss and common are
    # writable; .rodata, .data.rel.ro and the thread-local .tdata/.tbss are
    # not counted, as on macOS.
    set(SYMBOL_ARGS -t)
    set(WRITABLE_PATTERN
        "^[0-9a-fA-F]+ ......O (\\.data|\\.data\\.rel|\\.data\\.rel\\.local|\\.bss|\\*COM\\*)\t[0-9a-fA-F]+ +(.+)$")
    set(SYMBOL_MATCH_INDEX 2)
    # GCC names a function's static 'name.N', not clang's 'function.name',
    # so the documented residue is matched by the static's own name, each
    # entry standing for one symbol.
    set(KNOWN_BY_NAME "")
    foreach(KNOWN IN LISTS POCO_KNOWN_MUTABLE)
        string(REGEX REPLACE "^.*\\." "" KNOWN_NAME "${KNOWN}")
        list(APPEND KNOWN_BY_NAME "${KNOWN_NAME}")
    endforeach()
endif()

execute_process(
    COMMAND "${SYMBOL_TOOL}" ${SYMBOL_ARGS} "${POCO_CORE_LIBRARY}"
    OUTPUT_VARIABLE NM_OUTPUT
    ERROR_VARIABLE NM_ERROR
    RESULT_VARIABLE NM_RESULT
)
if(NOT NM_RESULT EQUAL 0)
    message(FATAL_ERROR "${SYMBOL_TOOL} ${POCO_CORE_LIBRARY} failed (${NM_RESULT}): ${NM_ERROR}")
endif()

string(REPLACE "\n" ";" NM_LINES "${NM_OUTPUT}")

set(WRITABLE_SEEN "")
set(UNEXPECTED "")
foreach(NM_LINE IN LISTS NM_LINES)
    # The address column is part of the pattern: a REGEX REPLACE of it would
    # strip the hex-digit type letters (d, b, c) after it as well, since CMake
    # re-anchors ^ at each match.
    if(NOT NM_LINE MATCHES "${WRITABLE_PATTERN}")
        continue()
    endif()
    set(SYMBOL "${CMAKE_MATCH_${SYMBOL_MATCH_INDEX}}")
    string(STRIP "${SYMBOL}" SYMBOL)
    # Mach-O prefixes C identifiers with an underscore; ELF does not.
    if(APPLE)
        string(REGEX REPLACE "^_" "" SYMBOL "${SYMBOL}")
    endif()
    # Assembler-local labels, not program objects.
    if(SYMBOL MATCHES "^ltmp[0-9]+$")
        continue()
    endif()
    # At -O1+ the AArch64 backend pools internal globals into one anonymous
    # object, which erases the names this audit reads.  Passing would be a
    # lie: every static in the library is hiding inside that blob.
    if(SYMBOL MATCHES "^MergedGlobals")
        message(FATAL_ERROR
            "${POCO_CORE_LIBRARY} contains '${SYMBOL}': the compiler pooled "
            "its internal globals, so individual statics are invisible and "
            "this audit cannot see them.  Build poco_core with "
            "-mno-global-merge (poco/test/CMakeLists.txt attaches it when the "
            "compiler supports it).")
    endif()
    list(APPEND WRITABLE_SEEN "${SYMBOL}")
    if(APPLE)
        if(SYMBOL IN_LIST POCO_KNOWN_MUTABLE)
            continue()
        endif()
    elseif(SYMBOL MATCHES "^(.+)\\.[0-9]+$" AND CMAKE_MATCH_1 IN_LIST KNOWN_BY_NAME)
        list(FIND KNOWN_BY_NAME "${CMAKE_MATCH_1}" KNOWN_AT)
        list(REMOVE_AT KNOWN_BY_NAME ${KNOWN_AT})
        continue()
    endif()
    list(APPEND UNEXPECTED "${SYMBOL}")
endforeach()

if(NOT WRITABLE_SEEN)
    message(FATAL_ERROR
        "The symbol scan matched nothing at all in ${POCO_CORE_LIBRARY}. "
        "Either ${SYMBOL_TOOL}'s output format changed or the wrong file was passed; "
        "either way the test is vacuous and must not be reported as passing.")
endif()

list(REMOVE_DUPLICATES UNEXPECTED)
list(SORT UNEXPECTED)

if(UNEXPECTED)
    string(REPLACE ";" "\n  " UNEXPECTED_TEXT "${UNEXPECTED}")
    message(FATAL_ERROR
        "Mutable file-scope state in the embeddable poco core:\n  ${UNEXPECTED_TEXT}\n"
        "Two VMs on two threads share every object listed above.  Move it onto "
        "PocoVm, Poco_cb or the activation, or make it const if it is read-only. "
        "If it genuinely must stay shared, add it to POCO_KNOWN_MUTABLE in "
        "poco/test/verify-global-state.cmake and document why in "
        "poco/test/GLOBAL_STATE_INVENTORY.md.")
endif()

list(REMOVE_DUPLICATES WRITABLE_SEEN)
list(LENGTH WRITABLE_SEEN WRITABLE_COUNT)
message(STATUS
    "poco core carries no undocumented mutable file-scope state "
    "(${WRITABLE_COUNT} documented writable symbols in ${POCO_CORE_LIBRARY})")
