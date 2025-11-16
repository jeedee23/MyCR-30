#include "../../inc/MarlinConfig.h"
#include "../../MarlinCore.h"
#include "../../module/configuration_store.h"

#include "menu.h"

uint8_t lang = 0;
uint8_t language_change_font;

static inline void set_language_and_refresh(const uint8_t index) {
  if (index >= NUM_LANGUAGES) return;
  language_change_font = index;
  lang = language_change_font;
  (void)settings.save();
  ui.refresh();
}

static void set_select_font_english_to_eeprom()  { set_language_and_refresh(0); }
#if NUM_LANGUAGES > 1
  static void set_select_font_chinese_to_eeprom() { set_language_and_refresh(1); }
#endif
#if NUM_LANGUAGES > 2
  static void set_select_font_dutch_to_eeprom()   { set_language_and_refresh(2); }
#endif

void menu_language()
{
  START_MENU();
  BACK_ITEM(MSG_MAIN);

  MENU_ITEM(function, MSG_ENGLISH_LANGUAGE, set_select_font_english_to_eeprom);
#if NUM_LANGUAGES > 1
  MENU_ITEM(function, MSG_CHINESE_LANGUAGE, set_select_font_chinese_to_eeprom);
#endif
#if NUM_LANGUAGES > 2
  MENU_ITEM(function, MSG_DUTCH_LANGUAGE, set_select_font_dutch_to_eeprom);
#endif

  END_MENU();
}