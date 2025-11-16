/**
 * Marlin 3D Printer Firmware
 * Copyright (c) 2020 MarlinFirmware [https://github.com/MarlinFirmware/Marlin]
 *
 * Based on Sprinter and grbl.
 * Copyright (c) 2011 Camiel Gubbels / Erik van der Zalm
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 */

#include "../../../inc/MarlinConfig.h"

#if HAS_MULTI_LANGUAGE

#include "../../gcode.h"
#include "../../MarlinCore.h"
#include "../../core/multi_language.h"
#include "../../module/configuration_store.h"
#include "../../lcd/ultralcd.h"

/**
 * M414: M414: Select multi language menu
 *
 * Parameters
 *  S<int>    : Index of the target language (0-based)
 */
void GcodeSuite::M414() 
{
  if (!parser.seen('S')) return;

  const int16_t requested = parser.value_int();
  const uint8_t selected = constrain(requested, 0, int(NUM_LANGUAGES) - 1);

  language_change_font = selected;
  lang = selected;
  (void)settings.save();
  ui.refresh();
}

#endif // HAS_MULTI_LANGUAGE
