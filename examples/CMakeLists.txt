add_executable(rapport-demo demo.cpp)
target_link_libraries(rapport-demo PRIVATE rapport::rapport)

add_executable(rapport-canvas canvas.cpp)
target_link_libraries(rapport-canvas PRIVATE rapport::rapport)

add_executable(rapport-frame frame.cpp)
target_link_libraries(rapport-frame PRIVATE rapport::rapport)
if(WIN32)
    target_link_libraries(rapport-frame PRIVATE d3d11 dxgi)
endif()

# Only build the examples covered by the AppKit preview.
if(NOT APPLE)
    # Its shaders need a compiler; without one it's left out, so that a build
    # without (glslang, say) still configures.
    rapport_find_shader_compiler()
    if(RAPPORT_SHADER_COMPILER)
        add_executable(rapport-gpu gpu.cpp)
        target_link_libraries(rapport-gpu PRIVATE rapport::rapport)
        foreach(shader scale fill pattern show_count)
            rapport_add_shader(rapport-gpu NAME ${shader} SOURCE shaders/${shader}.hlsl)
        endforeach()
        rapport_add_shader(rapport-gpu NAME count SOURCE shaders/count.hlsl STAGE compute)
    else()
        message(STATUS "rapport: skipping the rapport-gpu example (no shader compiler: dxc or glslang)")
    endif()

    add_executable(rapport-print print.cpp)
    target_link_libraries(rapport-print PRIVATE rapport::rapport)

    add_executable(rapport-theme-roles theme_roles.cpp)
    target_link_libraries(rapport-theme-roles PRIVATE rapport::rapport)

    add_executable(rapport-list-dnd list_dnd.cpp)
    target_link_libraries(rapport-list-dnd PRIVATE rapport::rapport)

    add_executable(rapport-split-show split_show.cpp)
    target_link_libraries(rapport-split-show PRIVATE rapport::rapport)

    add_executable(rapport-lazy-tree lazy_tree.cpp)
    target_link_libraries(rapport-lazy-tree PRIVATE rapport::rapport)

    add_executable(rapport-frames frames.cpp)
    target_link_libraries(rapport-frames PRIVATE rapport::rapport)

    add_executable(rapport-document-tabs document_tabs.cpp)
    target_link_libraries(rapport-document-tabs PRIVATE rapport::rapport)

    add_executable(rapport-side-pane side_pane.cpp)
    target_link_libraries(rapport-side-pane PRIVATE rapport::rapport)

    add_executable(rapport-gallery gallery.cpp)
    target_link_libraries(rapport-gallery PRIVATE rapport::rapport)
    if(NOT MSVC)
        target_compile_options(rapport-gallery PRIVATE -Wno-missing-field-initializers)
    endif()
elseif(TARGET rapport_cocoa AND NOT RAPPORT_STATIC)
    foreach(example rapport-demo rapport-canvas rapport-frame)
        add_dependencies(${example} rapport_cocoa)
    endforeach()
endif()

# Static builds link the backends in and register them (RAPPORT_BUILTIN_BACKEND)
# from a generated source, since registrations inside a static library are
# dropped by the linker.
if(RAPPORT_STATIC)
    set(builtins_cpp ${CMAKE_CURRENT_BINARY_DIR}/builtin_backends.cpp)
    set(builtins "#include \"rapport/rapport.h\"\n")
    set(backend_targets)
    foreach(backend null gtk3 gtk4 win32 cocoa)
        if(TARGET rapport::backend_${backend})
            string(APPEND builtins "RAPPORT_BUILTIN_BACKEND(${backend});\n")
            list(APPEND backend_targets rapport::backend_${backend})
        endif()
    endforeach()
    file(GENERATE OUTPUT ${builtins_cpp} CONTENT "${builtins}")
    foreach(example rapport-demo rapport-gallery rapport-canvas rapport-frame rapport-gpu rapport-print rapport-list-dnd
                    rapport-theme-roles rapport-split-show rapport-side-pane rapport-lazy-tree rapport-frames
                    rapport-document-tabs)
        if(NOT TARGET ${example})
            continue()
        endif()
        target_sources(${example} PRIVATE ${builtins_cpp})
        target_link_libraries(${example} PRIVATE ${backend_targets})
    endforeach()
endif()

if(TARGET rapport::shell)
    rapport_add_shell_extension(rapport-shell-example
        NAME "rapport example" ID org.rapport.Example
        WINDOWS_CLSID {6B1D3F0E-8C2A-4E57-9A41-2F5C7D90B3E8}
        WINDOWS_COMMAND_CLSID {0057E5E9-128B-4A7F-9168-36128B7DB478}
        SOURCES shell_example.cpp)
endif()
