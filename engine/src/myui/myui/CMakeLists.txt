# myui — widget core: widget base, layout, event dispatch, window +
# window manager, built-in widgets.
add_library(myui STATIC
  my_widget.c
  my_layout.c
  my_event_dispatch.c
  my_style.c
  my_theme.c
  my_animator.c
  my_window.c
  my_window_vk_lcd.c
  my_window_manager.c
  my_undo_stack.c
  my_undo_manager.c
  my_ui_loader.c
  my_widget_class.c
  my_widget_class_builtin.c
  my_image_loader.c
  my_stb_image.c
  widgets/my_button.c
  widgets/my_label.c
  widgets/my_edit.c
  widgets/my_checkbox.c
  widgets/my_slider.c
  widgets/my_progress_bar.c
  widgets/my_chart.c
  widgets/my_chart_group.c
  widgets/my_list_view.c
  widgets/my_image.c
  widgets/my_text_area.c
  widgets/my_scroll_bar.c
  widgets/my_dialog.c
  widgets/my_menu.c
  widgets/my_rich_label.c
  widgets/my_scroll_view.c
  widgets/my_node.c
  widgets/my_node_view.c
  my_css.c
  echarts/my_echart_event.c
  echarts/my_echart_option.c
  echarts/my_echart_option_json.c
  echarts/my_echart_adapter.c
  echarts/my_echart.c
  echarts/my_echart_animation.c
)

set(MYUI_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." CACHE PATH
  "myui source root used by myui public headers")
set(MYUI_ENGINE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." CACHE PATH
  "engine source root used by myui public headers")
target_include_directories(myui PUBLIC ${MYUI_SOURCE_DIR} ${MYUI_ENGINE_SOURCE_DIR})

if(NOT TARGET mypal)
  message(FATAL_ERROR
    "myui requires the reusable mypal target; add mypal before myui")
endif()
target_link_libraries(myui PUBLIC myc myr mypal)

set(MYUI_THIRD_PARTY_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../external" CACHE PATH
  "myui third-party dependency directory")

if(MYUI_UI_YAML)
  target_compile_definitions(myui PUBLIC MYUI_UI_YAML)
endif()

if(MYUI_IMAGE_STB)
  target_compile_definitions(myui PUBLIC MYUI_IMAGE_STB)
endif()

target_include_directories(myui PRIVATE ${MYUI_THIRD_PARTY_DIR})

# third-party single-header libs: relax warnings ONLY for these TUs
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
  set_source_files_properties(my_stb_image.c PROPERTIES
    COMPILE_OPTIONS "-Wno-error;-Wno-pedantic;-Wno-unused-function;-Wno-unused-parameter;-Wno-type-limits")
endif()
