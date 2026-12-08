# Vendored, hash-pinned sources; no system Python/Excel or runtime download.
set(PERFCAT_ZLIB ${CMAKE_CURRENT_SOURCE_DIR}/vendor/zlib)
set(PERFCAT_XLSX ${CMAKE_CURRENT_SOURCE_DIR}/vendor/libxlsxwriter)
if(NOT EXISTS "${PERFCAT_XLSX}/include/xlsxwriter.h")
  message(FATAL_ERROR "Missing pinned libxlsxwriter sources")
endif()
add_library(perfcat-zlib STATIC
  ${PERFCAT_ZLIB}/adler32.c ${PERFCAT_ZLIB}/compress.c ${PERFCAT_ZLIB}/crc32.c
  ${PERFCAT_ZLIB}/deflate.c ${PERFCAT_ZLIB}/infback.c ${PERFCAT_ZLIB}/inffast.c
  ${PERFCAT_ZLIB}/inflate.c ${PERFCAT_ZLIB}/inftrees.c ${PERFCAT_ZLIB}/trees.c
  ${PERFCAT_ZLIB}/uncompr.c ${PERFCAT_ZLIB}/zutil.c)
target_include_directories(perfcat-zlib PUBLIC ${PERFCAT_ZLIB})
file(GLOB PERFCAT_XLSX_SOURCES CONFIGURE_DEPENDS ${PERFCAT_XLSX}/src/*.c)
# Keep pinned vendor sources untouched. Windows' small default stdio buffers
# otherwise turn multi-million-row XML into millions of filesystem operations.
# The generated wrapper keeps libxlsxwriter's bounded streaming/temporary-file
# behavior, with 1 MiB per open temporary stream (released by fclose).
file(READ "${PERFCAT_XLSX}/src/utility.c" PERFCAT_XLSX_UTILITY)
string(REPLACE "return tmpfileplus(tmpdir, NULL, NULL, 0);" "FILE *file = tmpfileplus(tmpdir, NULL, NULL, 0);\n    if (file) setvbuf(file, NULL, _IOFBF, 1024 * 1024);\n    return file;" PERFCAT_XLSX_UTILITY "${PERFCAT_XLSX_UTILITY}")
string(REPLACE "return tmpfile();" "FILE *file = tmpfile();\n    if (file) setvbuf(file, NULL, _IOFBF, 1024 * 1024);\n    return file;" PERFCAT_XLSX_UTILITY "${PERFCAT_XLSX_UTILITY}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/perfcat_xlsx_utility.c" "${PERFCAT_XLSX_UTILITY}")
list(REMOVE_ITEM PERFCAT_XLSX_SOURCES "${PERFCAT_XLSX}/src/utility.c")
list(APPEND PERFCAT_XLSX_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/generated/perfcat_xlsx_utility.c")
# Lossless fast DEFLATE for large raw worksheets. The ZIP contents and CRC
# validation remain identical; only the compression effort changes.
file(READ "${PERFCAT_XLSX}/src/packager.c" PERFCAT_XLSX_PACKAGER)
string(REPLACE "Z_DEFLATED, Z_DEFAULT_COMPRESSION" "Z_DEFLATED, Z_BEST_SPEED" PERFCAT_XLSX_PACKAGER "${PERFCAT_XLSX_PACKAGER}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/perfcat_xlsx_packager.c" "${PERFCAT_XLSX_PACKAGER}")
list(REMOVE_ITEM PERFCAT_XLSX_SOURCES "${PERFCAT_XLSX}/src/packager.c")
list(APPEND PERFCAT_XLSX_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/generated/perfcat_xlsx_packager.c")
add_library(perfcat-xlsx STATIC ${PERFCAT_XLSX_SOURCES}
  ${PERFCAT_XLSX}/third_party/minizip/ioapi.c
  ${PERFCAT_XLSX}/third_party/minizip/zip.c
  ${PERFCAT_XLSX}/third_party/minizip/unzip.c
  ${PERFCAT_XLSX}/third_party/tmpfileplus/tmpfileplus.c
  ${PERFCAT_XLSX}/third_party/md5/md5.c)
target_include_directories(perfcat-xlsx PUBLIC ${PERFCAT_XLSX}/include ${PERFCAT_XLSX}/third_party/minizip PRIVATE ${PERFCAT_XLSX}/third_party/tmpfileplus ${PERFCAT_XLSX}/third_party/md5)
target_link_libraries(perfcat-xlsx PUBLIC perfcat-zlib)
if(MSVC)
  target_sources(perfcat-xlsx PRIVATE ${PERFCAT_XLSX}/third_party/minizip/iowin32.c)
  target_compile_definitions(perfcat-xlsx PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(perfcat-xlsx PRIVATE /utf-8)
endif()
target_sources(perfcat-core-lib PRIVATE src/export_jobs.cpp)
add_executable(perfcat-export-worker src/export_worker.cpp)
target_include_directories(perfcat-export-worker PRIVATE "${CMAKE_SOURCE_DIR}/build/report-assets")
target_link_libraries(perfcat-export-worker PRIVATE perfcat-core-lib perfcat-xlsx)
if(WIN32)
  target_link_libraries(perfcat-export-worker PRIVATE xmllite)
endif()
if(MSVC)
  target_compile_options(perfcat-export-worker PRIVATE /utf-8 /EHsc /W4)
endif()
install(TARGETS perfcat-export-worker RUNTIME DESTINATION bin)
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/export_tests.cpp")
add_executable(perfcat-export-tests tests/export_tests.cpp)
target_link_libraries(perfcat-export-tests PRIVATE perfcat-core-lib perfcat-xlsx)
if(MSVC)
  target_compile_options(perfcat-export-tests PRIVATE /utf-8 /EHsc /W4)
endif()
add_test(NAME export-contracts COMMAND perfcat-export-tests $<TARGET_FILE:perfcat-export-worker> ${CMAKE_BINARY_DIR}/export-test-data)
endif()
