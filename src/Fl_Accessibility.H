//
// Internal interface of the accessibility code of the Fast Light Tool Kit (FLTK).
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

#ifndef FL_INTERNAL_ACCESSIBILITY_H
#define FL_INTERNAL_ACCESSIBILITY_H

struct Fl_Menu_Item;

// called by Fl_Window::show(); does something only the first time
void fl_accessibility_start();

// one of the menus that are open, from the menu bar or button outwards
struct Fl_Accessible_Menu {
  const Fl_Menu_Item *items; // the menu table shown
  int selected;              // index of the highlighted item, or -1
  bool is_bar;               // the menu bar itself
};

// implemented in Fl_Menu.cxx, which owns the state of the open menus
int fl_accessible_menus(Fl_Accessible_Menu *out, int max);
void fl_accessible_menu_pick(int level, int item, bool activate);
void fl_accessible_menu_close();

#endif // FL_INTERNAL_ACCESSIBILITY_H
