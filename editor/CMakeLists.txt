# The editor application (ADR-0008, ADR-0029): the editor shell over one editor session. It compiles
# its UI shader at start-up with the shader compiler, which sanitizer builds leave out, so it is
# built only with ITH_BUILD_SHADER_COMPILER; its modules are built and tested headless without it.
if(NOT (TARGET ith_editor_ui AND ITH_BUILD_SHADER_COMPILER))
    return()
endif()

ith_add_application(ironthorn_editor
    KIND editor
    SOURCES Main.cpp
    MODULES
        foundation
        file_system
        jobs
        platform
        input
        rhi
        rhi_select
        render_graph
        shader_compiler
        reflection
        config
        ecs
        gameplay
        shapes
        asset_database
        asset_importers
        editor_core
        editor_ui)
ith_copy_shader_compiler_runtime(ironthorn_editor)
add_dependencies(ironthorn_editor ith_engine_config ith_editor_fonts)

# The editor started by CTest on SDL's offscreen driver, never on a desktop (ADR-0029 rule 18): it
# draws the shell, runs tests/editor/open_edit_save_reopen.json in a fresh project and exits 0, then
# runs the layout script tests/editor_core/scripts/layouts.json, the viewport script
# tests/editor_core/scripts/viewport.json, the Content Browser script
# tests/editor_core/scripts/content_browser.json and the Play In Editor script
# tests/editor_core/scripts/play_in_editor.json in the same project; and the editor_exit_gate tests
# build, save, quit, relaunch, reopen and play a scene in a project of their own.
# Once on the null device, and once on the software GPU (WARP, lavapipe; label gpu), which
# compiles and draws the UI shader for real; without a Vulkan driver the latter falls back to the
# null device. Not in Release: editor applications aren't built there.
if(IRONTHORN_BUILD_TESTS)
    foreach(backend null gpu)
        set(directory "${CMAKE_CURRENT_BINARY_DIR}/automation_${backend}")
        if(backend STREQUAL "null")
            set(arguments --backend null)
            set(labels "sample")
        else()
            set(arguments --adapter software)
            set(labels "sample;gpu")
        endif()
        # Tests of their own clear the folder and create an empty project; the run depends on them.
        add_test(NAME editor_automation_${backend}_clean
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${directory}"
            CONFIGURATIONS Debug RelWithDebInfo)
        add_test(NAME editor_automation_${backend}_project
            COMMAND ${CMAKE_COMMAND} -E make_directory "${directory}/Project/Content"
            CONFIGURATIONS Debug RelWithDebInfo)
        set_tests_properties(editor_automation_${backend}_clean editor_automation_${backend}_project PROPERTIES
            LABELS "${labels}"
            FIXTURES_SETUP editor_project_${backend})
        set_tests_properties(editor_automation_${backend}_project PROPERTIES DEPENDS editor_automation_${backend}_clean)
        add_test(NAME editor_automation_${backend}
            COMMAND ironthorn_editor --project "${directory}/Project" --user-dir "${directory}/User"
                --automation "${PROJECT_SOURCE_DIR}/tests/editor/open_edit_save_reopen.json" ${arguments}
            CONFIGURATIONS Debug RelWithDebInfo)
        # The layout commands (ADR-0040 rule 19) through the real dock space and Output Log panel.
        add_test(NAME editor_automation_${backend}_layouts
            COMMAND ironthorn_editor --project "${directory}/Project" --user-dir "${directory}/User"
                --automation "${PROJECT_SOURCE_DIR}/tests/editor_core/scripts/layouts.json" ${arguments}
            CONFIGURATIONS Debug RelWithDebInfo)
        # The viewport commands (ADR-0042 rule 29), and shapes placed with ith.entity.create, which
        # needs the editor to register the shapes module's reflection.
        add_test(NAME editor_automation_${backend}_viewport
            COMMAND ironthorn_editor --project "${directory}/Project" --user-dir "${directory}/User"
                --automation "${PROJECT_SOURCE_DIR}/tests/editor_core/scripts/viewport.json" ${arguments}
            CONFIGURATIONS Debug RelWithDebInfo)
        # The Content Browser commands and queries (ADR-0049 rule 27) over the editor's asset database.
        add_test(NAME editor_automation_${backend}_content
            COMMAND ironthorn_editor --project "${directory}/Project" --user-dir "${directory}/User"
                --automation "${PROJECT_SOURCE_DIR}/tests/editor_core/scripts/content_browser.json" ${arguments}
            CONFIGURATIONS Debug RelWithDebInfo)
        # The Play In Editor commands and query (ADR-0053 decision 28), started paused and stepped.
        add_test(NAME editor_automation_${backend}_play
            COMMAND ironthorn_editor --project "${directory}/Project" --user-dir "${directory}/User"
                --automation "${PROJECT_SOURCE_DIR}/tests/editor_core/scripts/play_in_editor.json" ${arguments}
            CONFIGURATIONS Debug RelWithDebInfo)
        set_tests_properties(editor_automation_${backend} editor_automation_${backend}_layouts
            editor_automation_${backend}_viewport editor_automation_${backend}_content editor_automation_${backend}_play
            PROPERTIES
            LABELS "${labels}"
            FIXTURES_REQUIRED editor_project_${backend}
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen"
            TIMEOUT 300)
        set_tests_properties(editor_automation_${backend}_layouts PROPERTIES DEPENDS editor_automation_${backend})
        set_tests_properties(editor_automation_${backend}_viewport PROPERTIES
            DEPENDS editor_automation_${backend}_layouts)
        set_tests_properties(editor_automation_${backend}_content PROPERTIES
            DEPENDS editor_automation_${backend}_viewport)
        set_tests_properties(editor_automation_${backend}_play PROPERTIES
            DEPENDS editor_automation_${backend}_content)

        # The editor across a quit and a relaunch: one editor process builds a scene in a new level
        # and saves it (tests/editor/exit_gate_build_save.json) and exits; a second one, started
        # afresh on the same project and user folder, opens the level, checks every entity, name,
        # property and parent, plays it, and checks that stopping leaves the level as it was
        # (tests/editor/exit_gate_reopen_play.json). Its own empty project per backend and
        # configuration, so no other run can write it; the second run requires the first one as a
        # fixture, so it never runs on a level the first one didn't save.
        set(gate "${CMAKE_CURRENT_BINARY_DIR}/exit_gate_${backend}_$<CONFIG>")
        add_test(NAME editor_exit_gate_${backend}_clean
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${gate}"
            CONFIGURATIONS Debug RelWithDebInfo)
        add_test(NAME editor_exit_gate_${backend}_project
            COMMAND ${CMAKE_COMMAND} -E make_directory "${gate}/Project/Content"
            CONFIGURATIONS Debug RelWithDebInfo)
        set_tests_properties(editor_exit_gate_${backend}_clean editor_exit_gate_${backend}_project PROPERTIES
            LABELS "${labels}"
            FIXTURES_SETUP editor_exit_gate_project_${backend})
        set_tests_properties(editor_exit_gate_${backend}_project PROPERTIES DEPENDS editor_exit_gate_${backend}_clean)
        add_test(NAME editor_exit_gate_${backend}_build_save
            COMMAND ironthorn_editor --project "${gate}/Project" --user-dir "${gate}/User"
                --automation "${PROJECT_SOURCE_DIR}/tests/editor/exit_gate_build_save.json" ${arguments}
            CONFIGURATIONS Debug RelWithDebInfo)
        add_test(NAME editor_exit_gate_${backend}_reopen_play
            COMMAND ironthorn_editor --project "${gate}/Project" --user-dir "${gate}/User"
                --automation "${PROJECT_SOURCE_DIR}/tests/editor/exit_gate_reopen_play.json" ${arguments}
            CONFIGURATIONS Debug RelWithDebInfo)
        set_tests_properties(editor_exit_gate_${backend}_build_save editor_exit_gate_${backend}_reopen_play PROPERTIES
            LABELS "${labels}"
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen"
            TIMEOUT 300)
        set_tests_properties(editor_exit_gate_${backend}_build_save PROPERTIES
            FIXTURES_REQUIRED editor_exit_gate_project_${backend}
            FIXTURES_SETUP editor_exit_gate_level_${backend})
        set_tests_properties(editor_exit_gate_${backend}_reopen_play PROPERTIES
            FIXTURES_REQUIRED "editor_exit_gate_project_${backend};editor_exit_gate_level_${backend}")
    endforeach()
endif()
