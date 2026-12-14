# Called by rapport_add_shell_extension with the application's existing
# provider target and the same identity as the other shell adapters.
function(rapport_build_finder_extension target info)
    set(app ${ARG_MACOS_BUNDLE})
    set(finder "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/macos")
    if(NOT EXISTS "${finder}/extension.mm")
        set(finder "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/macos")
    endif()
    get_target_property(executable ${app} OUTPUT_NAME)
    if(NOT executable)
        set(executable "${app}")
    endif()
    get_target_property(version ${app} MACOSX_BUNDLE_BUNDLE_VERSION)
    if(NOT version)
        set(version "${PROJECT_VERSION}")
    endif()
    if(NOT ARG_MACOS_SIGN_IDENTITY)
        set(ARG_MACOS_SIGN_IDENTITY "-")
    endif()
    if(NOT ARG_MACOS_TOOLBAR_SYMBOL)
        set(ARG_MACOS_TOOLBAR_SYMBOL folder)
    endif()
    if(NOT ARG_MACOS_TOOLBAR_TIP)
        set(ARG_MACOS_TOOLBAR_TIP "${ARG_NAME}")
    endif()
    string(REPLACE "&" "&amp;" display "${ARG_NAME}")
    string(REPLACE "<" "&lt;" display "${display}")
    string(REPLACE "&" "&amp;" tip "${ARG_MACOS_TOOLBAR_TIP}")
    string(REPLACE "<" "&lt;" tip "${tip}")

    # The sandboxed Finder extension has no provider code. Only its private
    # XPC service reads application settings, queries badges and runs actions.
    set(service ${target}-service)
    set(extension ${target}-finder)
    add_executable(${service} "${finder}/service.mm" ${info})
    target_link_libraries(${service} PRIVATE ${target}_provider "-framework Security")
    add_executable(${extension} "${finder}/extension.mm")
    target_link_libraries(${extension} PRIVATE "-framework FinderSync" "-framework AppKit")
    target_link_options(${extension} PRIVATE -fapplication-extension -Wl,-e,_NSExtensionMain)
    target_compile_options(${extension} PRIVATE -fapplication-extension)
    foreach(tool ${service} ${extension})
        set_target_properties(${tool} PROPERTIES OBJCXX_STANDARD 23)
        target_compile_options(${tool} PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    endforeach()

    set(metadata "${CMAKE_CURRENT_BINARY_DIR}/${target}-finder-info")
    foreach(name Finder Shell)
        configure_file("${finder}/${name}.plist.in" "${metadata}/${name}.plist" @ONLY)
    endforeach()
    set(appex "$<TARGET_BUNDLE_DIR:${app}>/Contents/PlugIns/${executable}Finder.appex")
    set(xpc "${appex}/Contents/XPCServices/${executable}Shell.xpc")
    set_property(TARGET ${app} APPEND PROPERTY LINK_DEPENDS
        "$<TARGET_FILE:${service}>" "$<TARGET_FILE:${extension}>" ${ARG_MACOS_RESOURCES}
        "${finder}/Finder.entitlements" "${metadata}/Finder.plist" "${metadata}/Shell.plist")
    # Each build supplies the complete resource list, including after icon removals.
    add_custom_command(TARGET ${app} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${appex}" VERBATIM)
    if(ARG_MACOS_RESOURCES)
        add_custom_command(TARGET ${app} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${appex}/Contents/Resources"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ARG_MACOS_RESOURCES}
                    "${appex}/Contents/Resources/" VERBATIM)
    endif()
    # Sign inside out. The app signs its own bundle after this step.
    add_custom_command(TARGET ${app} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${appex}/Contents/MacOS" "${xpc}/Contents/MacOS"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${service}>" "${xpc}/Contents/MacOS/${executable}Shell"
        COMMAND ${CMAKE_COMMAND} -E copy "${metadata}/Shell.plist" "${xpc}/Contents/Info.plist"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${extension}>" "${appex}/Contents/MacOS/${executable}Finder"
        COMMAND ${CMAKE_COMMAND} -E copy "${metadata}/Finder.plist" "${appex}/Contents/Info.plist"
        COMMAND /usr/bin/codesign --force --sign "${ARG_MACOS_SIGN_IDENTITY}" "${xpc}"
        COMMAND /usr/bin/codesign --force --sign "${ARG_MACOS_SIGN_IDENTITY}"
                --entitlements "${finder}/Finder.entitlements" "${appex}" VERBATIM)
endfunction()
