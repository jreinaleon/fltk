//
// Layer-shell (zwlr_layer_shell_v1) support for the Fast Light Tool Kit (FLTK).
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

/**
 \file Fl_Wayland_Layer_Shell.H
 \brief Hooks of the Wayland drivers into the layer-shell code.

 All the layer-shell code is in Fl_Wayland_Layer_Shell.cxx (with the public
 functions declared in FL/wayland.H); the screen and window drivers only call
 the functions below.
 */

#ifndef FL_WAYLAND_LAYER_SHELL_H
#define FL_WAYLAND_LAYER_SHELL_H

#include <stdint.h>

struct wl_registry;
struct xdg_popup;
struct wld_window;
class Fl_Wayland_Window_Driver;

class Fl_Wayland_Layer_Shell {
public:
  /** Parameters given by fl_wl_layer_window() and friends to a window */
  struct params;
  /** Returns the parameters of \p dr, creating them (with no layer) if needed */
  static struct params *get_params(Fl_Wayland_Window_Driver *dr);
  /** Binds the global if it is zwlr_layer_shell_v1; returns false otherwise */
  static bool bind_global(struct wl_registry *registry, uint32_t id,
                          const char *interface, uint32_t version);
  /** Destroys the global, when the display is closed */
  static void close();
  /** Frees the parameters of a window driver */
  static void free_params(struct params *);
  /** Makes \p xid a layer surface; returns false if fl_wl_layer_window()
   was not called or if the compositor has no layer-shell */
  static bool make_surface(Fl_Wayland_Window_Driver *dr, struct wld_window *xid,
                           const char *default_namespace);
  /** Destroys the layer surface of \p xid */
  static void destroy_surface(struct wld_window *xid);
  /** Handles the resize of a shown layer window */
  static void resize(Fl_Wayland_Window_Driver *dr, struct wld_window *xid, int W, int H);
  /** Called for every new popup: if \p parent is a layer surface, attaches the popup
   to it and, for the first popup that is not a tooltip, grabs it */
  static void popup_created(struct wld_window *parent, struct xdg_popup *popup,
                            bool first_popup, bool is_tooltip);
  /** Called for popup_done sent by the compositor; returns true if it was handled */
  static bool popup_dismissed(struct xdg_popup *popup);
  /** Sends size, exclusive zone, margins and keyboard mode; the caller commits */
  static void apply(Fl_Wayland_Window_Driver *dr, struct wld_window *xid, int W, int H);
  /** Applies the parameters of \p dr again, if its layer surface is shown */
  static void update(Fl_Wayland_Window_Driver *dr);
};

#endif // FL_WAYLAND_LAYER_SHELL_H
