#include "test_framework.h"

#include "ui/imgui.h"
#include "myr/my_vgcanvas_break_rhi.h"
#include "myr/my_vgcanvas_break_rhi_internal.h"

#ifndef BREAK_TEST_ASSET_DIR
#error "BREAK_TEST_ASSET_DIR must name engine/assets"
#endif

TEST(imui_font_chain_covers_latin_and_cjk)
{
  const char *latin_only[] = {BREAK_TEST_ASSET_DIR "/LiberationSans-Regular.ttf"};
  const char *with_cjk[] = {BREAK_TEST_ASSET_DIR "/LiberationSans-Regular.ttf",
                            BREAK_TEST_ASSET_DIR "/fonts/NotoSansSC-VF.ttf"};
  const char *missing_first[] = {BREAK_TEST_ASSET_DIR "/no-such-font.ttf",
                                 BREAK_TEST_ASSET_DIR "/fonts/NotoSansSC-VF.ttf"};
  my_font_t *font = imui_font_create(latin_only, 1u);
  ASSERT_NOT_NULL(font);
  ASSERT_TRUE(my_font_has_glyph(font, 'A'));
  ASSERT_TRUE(!my_font_has_glyph(font, 0x8BBEu)); /* U+8BBE in "settings" */
  my_font_destroy(font);
  font = imui_font_create(with_cjk, 2u);
  ASSERT_NOT_NULL(font);
  ASSERT_TRUE(my_font_has_glyph(font, 'A'));
  ASSERT_TRUE(my_font_has_glyph(font, 0x8BBEu));
  my_font_destroy(font);
  font = imui_font_create(missing_first, 2u);
  ASSERT_NOT_NULL(font);
  ASSERT_TRUE(my_font_has_glyph(font, 0x8BBEu));
  my_font_destroy(font);
  ASSERT_TRUE(imui_font_create(NULL, 1u) == NULL);
  ASSERT_TRUE(imui_font_create(latin_only, 0u) == NULL);
}

TEST(imgui_button_clicks_on_release)
{
  ImUI ui = {0};
  ui.mouse_x = 20.0f;
  ui.mouse_y = 20.0f;
  ui.mouse_down = true;
  imui_init(&ui, NULL);
  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, 20.0f, 20.0f, true);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 80.0f);
  ASSERT_TRUE(!imui_button(&ui, 1, "OK"));
  imui_end(&ui, NULL);

  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, 20.0f, 20.0f, false);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 80.0f);
  ASSERT_TRUE(imui_button(&ui, 1, "OK"));
  imui_end(&ui, NULL);
}

TEST(imgui_controls_update_values)
{
  ImUI ui = {0};
  bool checked = false;
  bool open = false;
  i32 selected = 0;
  i32 level = 0;

  imui_init(&ui, NULL);
  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, 20.0f, 20.0f, true);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 200.0f);
  ASSERT_TRUE(!imui_checkbox(&ui, 1, "check", &checked));
  imui_end(&ui, NULL);

  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, 20.0f, 20.0f, false);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 200.0f);
  ASSERT_TRUE(imui_checkbox(&ui, 1, "check", &checked));
  ASSERT_TRUE(checked);
  imui_end(&ui, NULL);

  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, 20.0f, 20.0f, true);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 200.0f);
  (void)imui_collapsing_header(&ui, 2, "group", &open);
  imui_end(&ui, NULL);
  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, 20.0f, 20.0f, false);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 200.0f);
  ASSERT_TRUE(imui_collapsing_header(&ui, 2, "group", &open));
  ASSERT_TRUE(open);
  imui_end(&ui, NULL);

  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, 20.0f, 20.0f, true);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 200.0f);
  (void)imui_radio(&ui, 3, "option", &selected, 7);
  imui_end(&ui, NULL);
  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, 20.0f, 20.0f, false);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 200.0f);
  ASSERT_TRUE(imui_radio(&ui, 3, "option", &selected, 7));
  ASSERT_EQ(selected, 7);
  imui_end(&ui, NULL);

  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, 120.0f, 20.0f, true);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 200.0f);
  ASSERT_TRUE(imui_slider_int(&ui, 4, "level", &level, 0, 3));
  ASSERT_EQ(level, 3);
  imui_end(&ui, NULL);

  imui_reset_input(&ui, false);
  ASSERT_EQ(ui.active_id, 0u);
}

/* Press a fresh int slider at press_x, then drag to drag_x with the button
 * held (no hit test while active); returns the value. The panel is x
 * 10..130 with pad 6, so the track spans x 16..124 (w 108). */
static i32 slider_int_drag(f32 press_x, f32 drag_x, i32 minv, i32 maxv)
{
  ImUI ui = {0};
  i32 value = 7;
  imui_init(&ui, NULL);
  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, press_x, 20.0f, true);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 200.0f);
  (void)imui_slider_int(&ui, 4, "level", &value, minv, maxv);
  imui_end(&ui, NULL);
  imui_begin(&ui, 320.0f, 240.0f, 320.0f, 240.0f, drag_x, 20.0f, true);
  imui_panel(&ui, 10.0f, 10.0f, 120.0f, 200.0f);
  (void)imui_slider_int(&ui, 4, "level", &value, minv, maxv);
  imui_end(&ui, NULL);
  return value;
}

#define SLIDER_X(t) (16.0f + 108.0f * (t))

/* The int slider mapped in f32 and cast (i32)(v + 0.5f): negatives rounded
 * toward zero (-1.8 became -1), and an INT32_MAX bound became 2^31 in f32,
 * whose conversion to i32 is undefined behaviour once a drag reaches it. */
TEST(imgui_slider_int_rounds_negative_and_extreme_ranges)
{
  /* [-3, 0] */
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), SLIDER_X(0.1f), -3, 0), -3);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), SLIDER_X(0.4f), -3, 0), -2);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), SLIDER_X(0.75f), -3, 0), -1);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), SLIDER_X(0.95f), -3, 0), 0);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), -500.0f, -3, 0), -3);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), 900.0f, -3, 0), 0);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.45f), SLIDER_X(0.45f), -10, -5), -8);
  /* [0, INT32_MAX] and the full i32 range: the ends stay exact */
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), 900.0f, 0, INT32_MAX), INT32_MAX);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), -500.0f, 0, INT32_MAX), 0);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), 900.0f, INT32_MIN, INT32_MAX),
            INT32_MAX);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), -500.0f, INT32_MIN, INT32_MAX),
            INT32_MIN);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), SLIDER_X(0.5f), INT32_MIN,
                            INT32_MAX), 0);
  ASSERT_EQ(slider_int_drag(SLIDER_X(0.5f), 900.0f, INT32_MAX, INT32_MAX),
            INT32_MAX);
}

TEST(break_rhi_resize_preserves_or_clamps_device_clip)
{
  my_rect_t clip;

  /* A default full clip must grow with its physical drawable. */
  clip = my_vgcanvas_break_rhi_resize_clip(my_rect_init(0, 0, 160, 80),
                                           160u, 80u, 320u, 180u);
  ASSERT_EQ(clip.x, 0);
  ASSERT_EQ(clip.y, 0);
  ASSERT_EQ(clip.w, 320);
  ASSERT_EQ(clip.h, 180);

  /* A caller-provided clip remains bounded after a surface shrink. */
  clip = my_vgcanvas_break_rhi_resize_clip(my_rect_init(80, 20, 120, 70),
                                           320u, 180u, 160u, 80u);
  ASSERT_EQ(clip.x, 80);
  ASSERT_EQ(clip.y, 20);
  ASSERT_EQ(clip.w, 80);
  ASSERT_EQ(clip.h, 60);
}

TEST(break_rhi_aa_levels_map_to_transactional_targets)
{
  ASSERT_TRUE(my_vgcanvas_break_rhi_aa_level_is_supported(0));
  ASSERT_TRUE(my_vgcanvas_break_rhi_aa_level_is_supported(2));
  ASSERT_TRUE(!my_vgcanvas_break_rhi_aa_level_is_supported(1));
  ASSERT_TRUE(!my_vgcanvas_break_rhi_aa_level_is_supported(3));
  ASSERT_EQ(my_vgcanvas_break_rhi_sample_count_for_aa_level(0), 1u);
  ASSERT_EQ(my_vgcanvas_break_rhi_sample_count_for_aa_level(2), 2u);
}

TEST(break_rhi_resize_preserves_pending_aa_request)
{
  ASSERT_EQ(my_vgcanvas_break_rhi_preserved_pending_level(2, 1u), 2);
  ASSERT_EQ(my_vgcanvas_break_rhi_preserved_pending_level(2, 2u), -1);
  ASSERT_EQ(my_vgcanvas_break_rhi_preserved_pending_level(-1, 1u), -1);
  ASSERT_EQ(my_vgcanvas_break_rhi_preserved_pending_level(3, 1u), -1);
}

TEST_MAIN_BEGIN()
    RUN_TEST(imui_font_chain_covers_latin_and_cjk);
    RUN_TEST(imgui_button_clicks_on_release);
    RUN_TEST(imgui_controls_update_values);
    RUN_TEST(imgui_slider_int_rounds_negative_and_extreme_ranges);
    RUN_TEST(break_rhi_resize_preserves_or_clamps_device_clip);
    RUN_TEST(break_rhi_aa_levels_map_to_transactional_targets);
    RUN_TEST(break_rhi_resize_preserves_pending_aa_request);
TEST_MAIN_END()
