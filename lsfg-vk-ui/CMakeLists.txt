find_package(Qt6 REQUIRED COMPONENTS Quick)

qt_add_executable(lsfg-vk-ui
  "src/configuration.cpp"
  "src/interface.cpp"
  "src/main.cpp")

qt_add_resources(lsfg-vk-ui RESOURCES
  PREFIX "/"
  FILES
    "resources/dialogs/CenteredDialog.qml"
    "resources/dialogs/LargeDialog.qml"
    "resources/panes/Group.qml"
    "resources/panes/GroupEntry.qml"
    "resources/panes/Pane.qml"
    "resources/widgets/FileEdit.qml"
    "resources/widgets/FlowSlider.qml"
    "resources/widgets/List.qml"
    "resources/gay.pancake.lsfg-vk-ui.png"
    "resources/UI.qml")

target_link_libraries(lsfg-vk-ui
  PRIVATE lsfg-vk-config)

target_link_libraries(lsfg-vk-ui
  PRIVATE Qt6::Quick)

set_target_properties(lsfg-vk-ui PROPERTIES
  AUTOMOC ON
  AUTOUIC ON)

if(LSFGVK_CUSTOM_DEBUG)
  target_compile_options(lsfg-vk-ui PRIVATE
    -Wno-ctad-maybe-unsupported # Required by codegen
    -Wno-unsafe-buffer-usage-in-libc-call
    -Wno-unsafe-buffer-usage
    -Wno-global-constructors
    -Wno-float-equal) # Used by interface
endif()

install(TARGETS lsfg-vk-ui
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "resources/gay.pancake.lsfg-vk-ui.png"
  DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/256x256/apps")
install(FILES "resources/gay.pancake.lsfg-vk-ui.desktop"
  DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications")
