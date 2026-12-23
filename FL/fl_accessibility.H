//
// Accessibility (screen reader) API for the Fast Light Tool Kit (FLTK).
//
// Copyright 2026 by Bill Spitzak and others.
//
// This library is free software. Distribution and use rights are outlined in
// the file "COPYING" which should have been included with this file.  If this
// file is missing or damaged, see the license at:
//
//     https://www.fltk.org/COPYING.php
//
// Please see the following page on how to report bugs and issues:
//
//     https://www.fltk.org/bugs.php
//

/** \file FL/fl_accessibility.H
  What a program can add to the tree that FLTK publishes to screen readers.

  FLTK publishes its own widgets without any help. These functions are for what
  FLTK cannot know: the name of a control that only shows a picture, or the text
  of the cells an Fl_Table draws itself.

  The functions exist and do nothing when FLTK is built without
  FLTK_OPTION_ACCESSKIT, so a program does not need to check for it.
*/

#ifndef FL_ACCESSIBILITY_H
#define FL_ACCESSIBILITY_H

#include <FL/Fl_Export.H>

class Fl_Widget;
class Fl_Table;

/** Text of the cell (row, col) of a table, or NULL. The string is copied. */
typedef const char *(Fl_Accessible_Cell)(Fl_Table *table, int row, int col);

/** Name of \p w for screen readers, instead of its label or tooltip.
    The text is copied; NULL or "" removes it. */
FL_EXPORT void fl_accessible_name(Fl_Widget *w, const char *name);

/** Longer description of \p w. The text is copied; NULL or "" removes it. */
FL_EXPORT void fl_accessible_description(Fl_Widget *w, const char *text);

/** Gives the text of the cells of \p table. */
FL_EXPORT void fl_accessible_table(Fl_Table *table, Fl_Accessible_Cell *cell);

/** Asks the screen reader to say \p text, for changes that move no focus. */
FL_EXPORT void fl_accessible_announce(const char *text);

/** True while a screen reader (or another AT-SPI client) is listening. */
FL_EXPORT bool fl_accessible_active();

#endif // FL_ACCESSIBILITY_H
