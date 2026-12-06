/* The title menu: its items, drawn as a list, a Clay card or touch buttons, and its input. */

#include "app.h"

char continue_here_label[64], continue_server_label[64];

static const char *title_item_label(int item)
{
	switch (item) {
	case TITLE_START: return config.title_start;
	case TITLE_LOAD: return config.title_load;
	case TITLE_OPTIONS: return config.title_options;
	case TITLE_EXTRAS: return config.title_extras;
	case TITLE_ENDINGS: return config.labels[LABEL_ENDINGS];
	case TITLE_GUIDE: return config.labels[LABEL_GUIDE];
	case TITLE_SYNC: return config.labels[LABEL_SYNC];
	case TITLE_CONTINUE: return "Continue";
	case TITLE_KIRIKIRI: return "Play (KiriKiri)";
	case TITLE_KIRIKIRI_IMPORT: return "Import saves";
	case TITLE_ONSCRIPTER: return "Play (ONScripter)";
	case TITLE_ONSCRIPTER_IMPORT: return "Import saves";
	case TITLE_WAIT: return "Checking the server...";
	case TITLE_HERE: return continue_here_label;
	case TITLE_SERVER: return continue_server_label;
	default: return "";
	}
}

void draw_title_menu(void)
{
	if (ui_one_picture()) {   /* one picture: the game's menu picture, a Clay card over it */
		draw_backdrop(IMG_MENU_BG, 255);
		const char *labels[9];
		for (int index = 0; index < title_count; ++index) labels[index] = title_item_label(title_items[index]);
		clay_choice_panel(config.title[0] != '\0' ? config.title : game_name, NULL, labels, title_count, &title_cursor,
			notice[0] != '\0' ? notice : HINT("Up / Down choose   A confirm   B game list"));
		return;
	}
	draw_backdrop(IMG_MENU_BG, 255);
	const char *title = config.title[0] != '\0' ? config.title : game_name;
	draw_line(title, 24, 25, 0.8f, theme_accent(), Z_OVERLAY_TEXT, TOP_W - 48);
	rect(40, 58, TOP_W - 80, 1, theme_accent(), Z_OVERLAY);
	/* up to 4 rows at the usual spacing; more (Endings, Guide) closer together */
	float spacing = title_count > 4 ? 146.0f / (float)title_count : 34.0f;
	float first = title_count > 4 ? 68.0f : 76.0f;
	for (int index = 0; index < title_count; ++index) {
		draw_list_row(first + (float)index * spacing,
			title_item_label(title_items[index]), index == title_cursor);
		hot_add(40, first + (float)index * spacing, TOP_W - 80, 22, &title_cursor, index);
	}
#ifdef VN_SDL
	int one_screen = vn_desktop_mode();
#else
	int one_screen = 0;   /* 3DS: the notice is on the bottom screen */
#endif
	if (notice[0] != '\0' && one_screen) {   /* one screen: the notice where the hint was */
		draw_line(notice, 40, 224, 0.4f, C2D_Color32(255, 200, 120, 255), Z_OVERLAY_TEXT, TOP_W - 80);
	} else {
		draw_line(HINT("D-pad choose   A confirm   B game list"), 40, 224, 0.4f,
			C2D_Color32(150, 170, 165, 255), Z_OVERLAY_TEXT, 0.0f);
	}
}

static const char *title_item_label(int item);

int title_touch_labels(const char **labels)
{
	for (int index = 0; index < title_count; ++index) labels[index] = title_item_label(title_items[index]);
	return title_count;
}

static void choose_title_item(void)
{
	switch (title_items[title_cursor]) {
	case TITLE_CONTINUE:
		continue_start();
		break;
	case TITLE_HERE:
		continue_local();
		break;
	case TITLE_SERVER:
		continue_server();
		break;
	case TITLE_START:
		begin_game();
		break;
	case TITLE_KIRIKIRI:
		play_engine();
		break;
	case TITLE_ONSCRIPTER:
		play_engine();
		break;
	case TITLE_ONSCRIPTER_IMPORT:
		onscripter_import(1, notice, sizeof(notice), NULL);
		onscripter_load_globals();
		build_title_items();
		break;
	case TITLE_LOAD:
		open_panel(PANEL_LOAD);
		break;
	case TITLE_ENDINGS:
		open_panel(PANEL_ENDINGS);
		break;
	case TITLE_GUIDE:
		open_panel(PANEL_GUIDE);
		break;
	case TITLE_SYNC:
		open_panel(PANEL_SYNC);
		break;
	case TITLE_KIRIKIRI_IMPORT:
		kirikiri_import_open(0);
		break;
	case TITLE_OPTIONS:
		open_panel(PANEL_OPTIONS);
		break;
	case TITLE_EXTRAS:
		start_extras();
		break;
	}
}

void handle_title_input(u32 down, u32 repeat)
{
	if (down & KEY_B) {
		if (title_items[0] == TITLE_WAIT || title_items[0] == TITLE_HERE || title_items[0] == TITLE_SERVER) {
			build_title_items();   /* back from Continue's question */
			return;
		}
		leave_game();
		return;
	}
	if (list_extra_chosen(down)) {
		leave_game();   /* Game list */
		return;
	}
	list_nav_grid(&title_cursor, title_count, repeat);
	if (down & KEY_A) {
		choose_title_item();
		return;
	}
	if (down & KEY_TOUCH) {
		touchPosition touch;
		hidTouchRead(&touch);
		const char *labels[8];
		Button buttons[10];
		int count = title_touch_labels(labels);
		int hit = hit_button(buttons, touch_list_buttons(buttons, labels, count, "Game list"), &touch);
		if (hit >= 0 && hit < count) {
			title_cursor = hit;
			choose_title_item();
		} else if (hit == count) {
			leave_game();
		}
	}
}
