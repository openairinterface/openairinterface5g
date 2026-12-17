# SPDX-License-Identifier: LicenseRef-CSSL-1.0

if (ENABLE_TESTS)
    # add_nr_fapi_test(<name> <codec> <labels> [NO_AERIAL|AERIAL_ONLY]): build
    # <name>_test.c against <codec> and register it as ctest <name>_test with
    # <labels>. With OAI_AERIAL the codec is built with ENABLE_AERIAL, so the same
    # tests cover the cuBB wire format. NO_AERIAL skips a test there: OAI packs that
    # message only for cuBB and leaves out what cuBB doesn't take, so it doesn't
    # round-trip. AERIAL_ONLY tests need ENABLE_AERIAL and run only with OAI_AERIAL.
    function(add_nr_fapi_test name codec labels)
        if ((OAI_AERIAL AND "NO_AERIAL" IN_LIST ARGN) OR (NOT OAI_AERIAL AND "AERIAL_ONLY" IN_LIST ARGN))
            return()
        endif ()
        add_executable(${name}_test ${name}_test.c)
        target_link_libraries(${name}_test PUBLIC ${codec})
        target_link_libraries(${name}_test PRIVATE pthread UTIL ${T_LIB} minimal_lib)
        add_dependencies(tests ${name}_test)
        add_test(${name}_test ${name}_test)
        set_tests_properties(${name}_test PROPERTIES LABELS "${labels}")
    endfunction()

    add_subdirectory(p5)
    add_subdirectory(p7)

    add_executable(nfapi_pull_push_test nfapi_pull_push_test.c)
    target_link_libraries(nfapi_pull_push_test PRIVATE nfapi_common pthread UTIL ${T_LIB} minimal_lib)
    add_dependencies(tests nfapi_pull_push_test)
    add_test(nfapi_pull_push_test nfapi_pull_push_test)
    set_tests_properties(nfapi_pull_push_test PROPERTIES LABELS "fapi")
endif ()
