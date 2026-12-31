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

#include <FL/platform.H>
#include "Fl_Wayland_Layer_Shell.H"
#include "Fl_Wayland_Window_Driver.H"
#include "Fl_Wayland_Screen_Driver.H"
#include "Fl_Wayland_Graphics_Driver.H"
#include "xdg-shell-client-protocol.h"
#if HAVE_WP_FRACTIONAL_SCALE
#  include "viewporter-client-protocol.h"
#endif
// the generated header uses "namespace" as a parameter name
#define namespace namespace_
#include "wlr-layer-shell-client-protocol.h"
#undef namespace
#include <FL/Fl.H>
#include <FL/Fl_Window.H>
#include <math.h>   // ceil()
#include <stdlib.h> // free()
#include <string.h> // strcmp(), strdup()


struct Fl_Wayland_Layer_Shell::params {
  int layer; // -1 until fl_wl_layer_window() is called
  int anchor;
  int exclusive_zone;
  int keyboard;
  int margin[4]; // top, right, bottom, left
  char *name_space;
};


static struct zwlr_layer_shell_v1 *layer_shell = NULL;
// the registry the global is bound from, NULL until it has been looked for
static struct wl_registry *layer_registry = NULL;
// the menu of a layer surface that holds an explicit popup grab
static struct xdg_popup *grabbed_popup = NULL;


static void registry_global(void *, struct wl_registry *registry, uint32_t id,
                            const char *interface, uint32_t version) {
  if (layer_shell || strcmp(interface, zwlr_layer_shell_v1_interface.name)) return;
  // version 3 has everything FLTK uses (popups), on-demand keyboard needs 4
  uint32_t v = version < 4 ? version : 4;
  layer_shell = (struct zwlr_layer_shell_v1 *)wl_registry_bind(registry, id,
                                                &zwlr_layer_shell_v1_interface, v);
}


static void registry_global_remove(void *, struct wl_registry *, uint32_t) {
}


static const struct wl_registry_listener registry_listener = {
  .global = registry_global,
  .global_remove = registry_global_remove,
};


static void sync_done(void *data, struct wl_callback *cb, uint32_t) {
  *(struct wl_callback **)data = NULL;
  wl_callback_destroy(cb);
}


static const struct wl_callback_listener sync_listener = {
  .done = sync_done,
};


// Binds the layer-shell global, the first time a program asks for layer-shell, with a
// registry of its own (as libdecor does): other programs bind nothing.
static void bind_layer_shell() {
  if (layer_registry) return;
  struct wl_display *display = Fl_Wayland_Screen_Driver::wl_display;
  layer_registry = wl_display_get_registry(display);
  wl_registry_add_listener(layer_registry, &registry_listener, NULL);
  struct wl_callback *registry_cb = wl_display_sync(display);
  wl_callback_add_listener(registry_cb, &sync_listener, &registry_cb);
  while (registry_cb) {
    if (wl_display_dispatch(display) < 0) break; // the connection is lost
  }
}


void Fl_Wayland_Layer_Shell::close() {
  if (layer_shell) {
    zwlr_layer_shell_v1_destroy(layer_shell);
    layer_shell = NULL;
  }
  if (layer_registry) {
    wl_registry_destroy(layer_registry);
    layer_registry = NULL;
  }
  grabbed_popup = NULL;
}


void Fl_Wayland_Layer_Shell::free_params(struct params *p) {
  if (!p) return;
  free(p->name_space);
  delete p;
}


Fl_Wayland_Layer_Shell::params *Fl_Wayland_Layer_Shell::get_params(Fl_Wayland_Window_Driver *dr) {
  if (!dr->layer_) {
    dr->layer_ = new params(); // all zero
    dr->layer_->layer = -1;
  }
  return dr->layer_;
}


static void layer_surface_configure(void *data, struct zwlr_layer_surface_v1 *layer_surface,
                                    uint32_t serial, uint32_t width, uint32_t height)
{
  struct wld_window *window = (struct wld_window*)data;
  zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
  Fl_Window *win = window->fl_win;
  Fl_Wayland_Window_Driver *dr = Fl_Wayland_Window_Driver::driver(win);
  float f = Fl::screen_scale(win->screen_num());
  int W = width ? int(ceil(width / f)) : win->w();
  int H = height ? int(ceil(height / f)) : win->h();
  if (window->buffer && (W != window->configured_width || H != window->configured_height)) {
    Fl_Wayland_Graphics_Driver::buffer_release(window);
  }
  dr->wait_for_expose_value = 0;
  if (W != win->w() || H != win->h()) {
    dr->in_handle_configure = true;
    win->size(W, H);
    dr->in_handle_configure = false;
  }
  window->configured_width = W;
  window->configured_height = H;
  Fl_Window_Driver::driver(win)->flush();
  win->clear_damage();
}


static void layer_surface_closed(void *data, struct zwlr_layer_surface_v1 *)
{
  // the compositor removed the surface (e.g. its output went away)
  struct wld_window *window = (struct wld_window*)data;
  Fl::handle(FL_CLOSE, window->fl_win);
}


static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
  .configure = layer_surface_configure,
  .closed = layer_surface_closed,
};


void Fl_Wayland_Layer_Shell::apply(Fl_Wayland_Window_Driver *dr, struct wld_window *xid,
                                   int W, int H)
{
  struct params *p = dr->layer_;
  float f = Fl::screen_scale(dr->pWindow->screen_num());
  // anchored to two opposite edges: the compositor chooses that dimension
  bool fill_w = (p->anchor & FL_WL_ANCHOR_LEFT) && (p->anchor & FL_WL_ANCHOR_RIGHT);
  bool fill_h = (p->anchor & FL_WL_ANCHOR_TOP) && (p->anchor & FL_WL_ANCHOR_BOTTOM);
  zwlr_layer_surface_v1_set_size(xid->layer_surface, fill_w ? 0 : int(W * f),
                                 fill_h ? 0 : int(H * f));
  zwlr_layer_surface_v1_set_exclusive_zone(xid->layer_surface,
      p->exclusive_zone > 0 ? int(p->exclusive_zone * f) : p->exclusive_zone);
  zwlr_layer_surface_v1_set_margin(xid->layer_surface, int(p->margin[0] * f),
      int(p->margin[1] * f), int(p->margin[2] * f), int(p->margin[3] * f));
  int kbd = p->keyboard;
  // on-demand keyboard focus needs version 4 of the protocol
  if (kbd == FL_WL_KEYBOARD_ON_DEMAND &&
      zwlr_layer_surface_v1_get_version(xid->layer_surface) < 4)
    kbd = FL_WL_KEYBOARD_NONE;
  zwlr_layer_surface_v1_set_keyboard_interactivity(xid->layer_surface, kbd);
}


bool Fl_Wayland_Layer_Shell::make_surface(Fl_Wayland_Window_Driver *dr,
                                          struct wld_window *xid,
                                          const char *default_namespace)
{
  struct params *p = dr->layer_;
  if (!layer_shell || !p || p->layer < 0) return false;
  xid->kind = Fl_Wayland_Window_Driver::LAYER;
  xid->layer_surface = zwlr_layer_shell_v1_get_layer_surface(layer_shell,
            xid->wl_surface, NULL, p->layer,
            p->name_space ? p->name_space : default_namespace);
  zwlr_layer_surface_v1_add_listener(xid->layer_surface, &layer_surface_listener, xid);
  zwlr_layer_surface_v1_set_anchor(xid->layer_surface, p->anchor);
  apply(dr, xid, dr->pWindow->w(), dr->pWindow->h());
  wl_surface_commit(xid->wl_surface);
  dr->pWindow->border(0);
  return true;
}


void Fl_Wayland_Layer_Shell::destroy_surface(struct wld_window *xid) {
  if (xid->layer_surface) {
    zwlr_layer_surface_v1_destroy(xid->layer_surface);
    xid->layer_surface = NULL;
  }
}


void Fl_Wayland_Layer_Shell::resize(Fl_Wayland_Window_Driver *dr, struct wld_window *xid,
                                    int W, int H)
{
  if (!xid->layer_surface) return;
  Fl_Wayland_Graphics_Driver::buffer_release(xid);
  xid->configured_width = W;
  xid->configured_height = H;
#if HAVE_WP_FRACTIONAL_SCALE
  if (xid->viewport) { // the size of the surface when using fractional scaling
    float f = Fl::screen_scale(dr->pWindow->screen_num());
    wp_viewport_set_destination(xid->viewport, W * f + .5f, H * f + .5f);
  }
#endif
  if (!dr->in_handle_configure) {
    apply(dr, xid, W, H);
    wl_surface_commit(xid->wl_surface);
  }
}


void Fl_Wayland_Layer_Shell::popup_created(struct wld_window *parent, struct xdg_popup *popup,
                                           bool first_popup, bool is_tooltip)
{
  if (popup == grabbed_popup) grabbed_popup = NULL; // the address of a destroyed popup
  if (parent->kind != Fl_Wayland_Window_Driver::LAYER || !parent->layer_surface) return;
  // a layer surface is not an xdg_surface: the popup is created without parent
  // and attached to the layer surface before the first commit
  zwlr_layer_surface_v1_get_popup(parent->layer_surface, popup);
  if (first_popup && !is_tooltip) {
    // A menu of a layer surface (a panel) must close when the user clicks
    // outside it, often on another client (the desktop) that FLTK never
    // hears about: with an explicit grab the compositor sends popup_done.
    // Its submenus are popups of the same client, so they keep working.
    // Not for tooltips: a grabbed tooltip would take the next click, which
    // the compositor uses to dismiss it (labwc 0.8).
    Fl_Wayland_Screen_Driver *scr_driver = (Fl_Wayland_Screen_Driver*)Fl::screen_driver();
    xdg_popup_grab(popup, scr_driver->get_wl_seat(), scr_driver->get_serial());
    grabbed_popup = popup;
  }
}


bool Fl_Wayland_Layer_Shell::popup_dismissed(struct xdg_popup *popup) {
  if (popup != grabbed_popup || !Fl::grab()) return false;
  // The user clicked outside a grabbed menu. End the menu loop as if Escape
  // was typed: FLTK then hides its submenus and the menu in the right order
  // (destroying this popup now, while a submenu still exists, is a protocol
  // error), and the loop does not show the menu again.
  Fl::e_keysym = FL_Escape;
  Fl::e_text = (char *)"";
  Fl::e_length = 0;
  Fl::handle(FL_KEYBOARD, Fl::grab());
  return true;
}


void Fl_Wayland_Layer_Shell::update(Fl_Wayland_Window_Driver *dr) {
  struct wld_window *xid = fl_wl_xid(dr->pWindow);
  if (xid && xid->kind == Fl_Wayland_Window_Driver::LAYER && xid->layer_surface) {
    apply(dr, xid, dr->pWindow->w(), dr->pWindow->h());
    wl_surface_commit(xid->wl_surface);
  }
}


// ---------------------------------------------------------------- public API

int fl_wl_layer_shell_available() {
  fl_open_display();
  if (!fl_wl_display()) return 0; // not the Wayland backend
  bind_layer_shell();
  return layer_shell != NULL;
}


void fl_wl_layer_window(Fl_Window *win, int layer, int anchor, int exclusive_zone,
                        int keyboard, const char *name_space) {
  fl_open_display();
  if (!fl_wl_display() || !win || win->parent()) return;
  bind_layer_shell();
  Fl_Wayland_Window_Driver *dr = Fl_Wayland_Window_Driver::driver(win);
  Fl_Wayland_Layer_Shell::params *p = Fl_Wayland_Layer_Shell::get_params(dr);
  p->layer = layer;
  p->anchor = anchor;
  p->exclusive_zone = exclusive_zone;
  p->keyboard = keyboard;
  free(p->name_space);
  p->name_space = name_space ? strdup(name_space) : NULL;
}


void fl_wl_layer_set_exclusive_zone(Fl_Window *win, int exclusive_zone) {
  if (!fl_wl_display() || !win) return;
  Fl_Wayland_Window_Driver *dr = Fl_Wayland_Window_Driver::driver(win);
  Fl_Wayland_Layer_Shell::get_params(dr)->exclusive_zone = exclusive_zone;
  Fl_Wayland_Layer_Shell::update(dr);
}


void fl_wl_layer_set_margin(Fl_Window *win, int top, int right, int bottom, int left) {
  if (!fl_wl_display() || !win) return;
  Fl_Wayland_Window_Driver *dr = Fl_Wayland_Window_Driver::driver(win);
  Fl_Wayland_Layer_Shell::params *p = Fl_Wayland_Layer_Shell::get_params(dr);
  p->margin[0] = top;
  p->margin[1] = right;
  p->margin[2] = bottom;
  p->margin[3] = left;
  Fl_Wayland_Layer_Shell::update(dr);
}
