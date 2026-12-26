cmake_minimum_required(VERSION 3.20)

file(READ "${CMAKE_SOURCE_DIR}/VERSION" _KDAL_VER_RAW)
string(STRIP "${_KDAL_VER_RAW}" _KDAL_VER)
project(kdal VERSION ${_KDAL_VER} LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Include KDAL CMake modules
list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

include(KDALToolchain OPTIONAL)
include(GNUInstallDirs)

# Compiler library (lexer + parser + sema + codegen)
add_subdirectory(compiler)

# kdality - runtime CLI + language toolchain
add_executable(kdality
	tools/kdality/main.c
	tools/kdality/kdalctl.c
	tools/kdality/compile.c
	tools/kdality/init.c
	tools/kdality/dtgen.c
	tools/kdality/simulate.c
	tools/kdality/testgen.c
	tools/kdality/lint.c)
target_compile_options(kdality PRIVATE -Wall -Wextra -pedantic -D_DEFAULT_SOURCE)
# where lint finds `import "kdal/stdlib/x.kdh"`: installed, then the source
# tree. Release builds leave the source tree out: its path is the build
# machine's, not the user's (docs/release-workflow.md, run 3).
option(KDALITY_SOURCE_STDLIB "kdality also looks in this source tree's lang/stdlib" ON)
target_compile_definitions(kdality PRIVATE
	KDAL_VERSION_STRING="${_KDAL_VER}"
	KDALITY_STDLIB_INSTALL="${CMAKE_INSTALL_FULL_DATADIR}/kdal/stdlib")
if(KDALITY_SOURCE_STDLIB)
	target_compile_definitions(kdality PRIVATE
		KDALITY_STDLIB_SOURCE="${CMAKE_SOURCE_DIR}/lang/stdlib")
endif()
target_include_directories(kdality PRIVATE
	${CMAKE_SOURCE_DIR}/include
	${CMAKE_SOURCE_DIR}/compiler/include)
target_link_libraries(kdality PRIVATE kdalc_lib)

# libFuzzer targets for kdality's dt-gen and lint (KDAL_FUZZ, clang; the
# option is declared in compiler/). The weekly quality gate runs them with
# the compiler's fuzz_lex_parse (A4-K1, docs/a4-tool-fuzz-20261226.md).
if(KDAL_FUZZ)
	set(_KDAL_TOOL_FUZZ_SAN -fsanitize=fuzzer,address,undefined
		-fno-sanitize-recover=undefined -fno-omit-frame-pointer)
	foreach(_t dtgen lint)
		add_executable(fuzz_${_t} tools/kdality/fuzz/fuzz_${_t}.c
			tools/kdality/${_t}.c)
		target_compile_options(fuzz_${_t} PRIVATE ${_KDAL_TOOL_FUZZ_SAN}
			-D_DEFAULT_SOURCE)
		target_link_options(fuzz_${_t} PRIVATE ${_KDAL_TOOL_FUZZ_SAN})
		target_compile_definitions(fuzz_${_t} PRIVATE
			KDAL_VERSION_STRING="${_KDAL_VER}"
			KDALITY_STDLIB_SOURCE="${CMAKE_SOURCE_DIR}/lang/stdlib")
		target_include_directories(fuzz_${_t} PRIVATE
			${CMAKE_SOURCE_DIR}/include
			${CMAKE_SOURCE_DIR}/compiler/include)
		target_link_libraries(fuzz_${_t} PRIVATE kdalc_lib)
	endforeach()
endif()

# kdc language examples (optional, requires kdality compile)
option(KDAL_ENABLE_KDC_EXAMPLES "Build .kdc language examples" OFF)
if(KDAL_ENABLE_KDC_EXAMPLES)
  include(CompileKDC)
  add_kdc_driver(uart_hello examples/kdc_hello/uart_hello.kdc)
  add_kdc_driver(i2c_sensor examples/kdc_hello/i2c_sensor.kdc)
endif()

# ── Install rules ─────────────────────────────────────────────────────

# Binaries
install(TARGETS kdality RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# Public kernel-space headers
install(DIRECTORY include/kdal
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        FILES_MATCHING PATTERN "*.h")

# Compiler headers (for downstream libkdalc users)
install(DIRECTORY compiler/include/
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/kdalc
        FILES_MATCHING PATTERN "*.h")

# Standard library .kdh files
install(DIRECTORY lang/stdlib/
        DESTINATION ${CMAKE_INSTALL_DATADIR}/kdal/stdlib
        FILES_MATCHING PATTERN "*.kdh")

# CMake package files
install(FILES
        cmake/KDALConfig.cmake
        cmake/KDALConfigVersion.cmake
        cmake/KDALTargets-installed.cmake
        cmake/KDALToolchain.cmake
        cmake/CompileKDC.cmake
        cmake/FindKDAL.cmake
        cmake/KDALTesting.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/KDAL
        OPTIONAL)

# Vim/Neovim plugin files
install(DIRECTORY editor/vim/vim-kdal/syntax
                  editor/vim/vim-kdal/ftdetect
                  editor/vim/vim-kdal/ftplugin
                  editor/vim/vim-kdal/plugin
                  editor/vim/vim-kdal/compiler
        DESTINATION ${CMAKE_INSTALL_DATADIR}/kdal/vim)

install(FILES editor/vim/vim-kdal/filetype.lua
	DESTINATION ${CMAKE_INSTALL_DATADIR}/kdal/vim)

# ── Uninstall target ─────────────────────────────────────────────────
if(NOT TARGET uninstall)
  configure_file(
    "${CMAKE_SOURCE_DIR}/cmake/cmake_uninstall.cmake.in"
    "${CMAKE_BINARY_DIR}/cmake_uninstall.cmake"
    IMMEDIATE @ONLY)
  add_custom_target(uninstall
    COMMAND ${CMAKE_COMMAND} -P "${CMAKE_BINARY_DIR}/cmake_uninstall.cmake")
endif()

# ── Convenience targets ───────────────────────────────────────────────

# Kernel module (kbuild wrapper - requires kernel headers)
set(KDIR "/lib/modules/${CMAKE_HOST_SYSTEM_VERSION}/build" CACHE PATH
    "Path to kernel build directory")
add_custom_target(module
	COMMAND ${CMAKE_MAKE_PROGRAM} -C ${KDIR} M=${CMAKE_SOURCE_DIR} modules
	WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
	COMMENT "Building KDAL kernel module via kbuild"
	VERBATIM)

# The documentation site is part of haven-docs (docs-haven.vercel.app/kdal/).
find_program(NPM npm)
if(NPM)
  # VS Code extension
  add_custom_target(vscode
	COMMAND ${NPM} install --no-audit --no-fund
	COMMAND ${NPM} exec -- @vscode/vsce package --no-dependencies
	WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/editor/vscode/kdal-lang
	COMMENT "Packaging KDAL VS Code extension"
	VERBATIM)
endif()

# End-to-end tests
add_custom_target(e2e
	COMMAND sh ${CMAKE_SOURCE_DIR}/scripts/e2e/run_all.sh
	WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
	COMMENT "Running KDAL E2E test suites"
	VERBATIM)

# Lint: the quality gate on the whole tree (checkpatch, cppcheck, clang-tidy,
# lizard, jscpd, shellcheck, ruff; see CONTRIBUTING.md)
add_custom_target(lint
	COMMAND ${CMAKE_SOURCE_DIR}/scripts/gate ci
	WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
	COMMENT "Running lint checks"
	VERBATIM)

# CI smoke tests
add_custom_target(ci
	COMMAND sh ${CMAKE_SOURCE_DIR}/scripts/ci/test.sh
	WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
	COMMENT "Running CI smoke tests"
	VERBATIM)

# ── Aggregate 'all' target (every buildable target) ──────────────────
# CMake's built-in 'all' only builds compiled targets (kdalc, kdality).
# This meta-target also builds the VS Code extension.
# Test/check targets (e2e, lint, ci) are excluded - run them separately.
set(_KDAL_ALL_DEPS kdalc kdalc_lib kdality)
if(NPM)
  list(APPEND _KDAL_ALL_DEPS vscode)
endif()
add_custom_target(kdal-all DEPENDS ${_KDAL_ALL_DEPS}
	COMMENT "Building all KDAL targets")

# CPack integration
include(KDALPackaging OPTIONAL)
