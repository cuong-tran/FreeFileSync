// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include <zen/build_info.h>
#include <memory>
#include <utility>
#include <vector>
#include <wx/menu.h>
#include <wx/window.h>
#if defined ZEN_MAC
    #include <wx/accel.h>
    #include <wx/app.h>
    #include <wx/translation.h>
    #include "edit_menu_mac.h"
#endif


namespace zen
{
#if defined ZEN_MAC
/*  macOS: text fields get Undo, Cut, Copy, Paste and Select All (and their Cmd shortcuts) from the Edit menu of the menu bar: without
    one, Cmd+V and Cmd+Z do nothing in dialogs (docs/MAC_TEST_REPORT.md, F6). Added in code, not in the wxFormBuilder-generated files  */
inline
wxMenu& addEditMenu(wxMenuBar& menuBar, size_t pos) //returns the Edit menu, owned by the menu bar
{
    /*  labels the .lng files translate ("Cu&t", "&Copy", "&Paste", "Select all"), the others through wxWidgets' catalog, which
        fff::setLanguage() fills from FreeFileSync/Source/localization_mac.h (docs/MAC_TEST_REPORT.md, F9)  */
    auto menuEdit = new wxMenu;
    menuEdit->Append(wxID_UNDO, wxGetTranslation(L"&Undo") + L"\tCtrl+Z"); //wxOSX: Ctrl = Cmd
    menuEdit->Append(wxID_REDO, wxGetTranslation(L"&Redo") + L"\tCtrl+Shift+Z");
    menuEdit->AppendSeparator();
    menuEdit->Append(wxID_CUT,       _("Cu&t")       + L"\tCtrl+X");
    menuEdit->Append(wxID_COPY,      _("&Copy")      + L"\tCtrl+C");
    menuEdit->Append(wxID_PASTE,     _("&Paste")     + L"\tCtrl+V");
    menuEdit->Append(wxID_SELECTALL, _("Select all") + L"\tCtrl+A");

    /*  wxOSX sends Cut/Copy/Paste/Select All to the first responder as the native actions; a text field handles them itself. Any other
        focused window (file grids, overview, configuration list, log, the rich text of message boxes) has no such action: AppKit takes
        the Cmd key for the menu before the window sees it, and wxOSX turns the action into wxEVT_MENU for this menu instead. Hand it to
        the focused window: first as that command (wxRichTextCtrl copies on wxID_COPY), else as the Cmd+<key> it handled before the
        Edit menu existed (the grids' Ctrl+C/Ctrl+A handlers; wxOSX: Cmd = ControlDown())  */
    for (const auto& [id, keyCode] : {std::pair{wxID_CUT, 'X'}, std::pair{wxID_COPY, 'C'}, std::pair{wxID_PASTE, 'V'}, std::pair{wxID_SELECTALL, 'A'}})
        menuEdit->Bind(wxEVT_MENU, [id, keyCode](wxCommandEvent& event)
        {
            wxWindow* focus = wxWindow::FindFocus();
            if (!focus || !focus->IsEnabled()) //a disabled window (e.g. the main window during comparison/synchronization) gets no input
                return;

            wxCommandEvent cmdEvent(wxEVT_MENU, id);
            cmdEvent.SetEventObject(focus);
            if (focus->GetEventHandler()->ProcessEvent(cmdEvent))
                return;

            //as wxWidgets delivers a real key press: first wxEVT_CHAR_HOOK, which propagates to the parents (e.g. the log panel's
            //Ctrl+A that selects the log whatever control of the panel has the focus), then, unless handled, wxEVT_KEY_DOWN
            auto makeKeyEvent = [&](wxEventType type)
            {
                wxKeyEvent keyEvent(type);
                keyEvent.m_keyCode = keyCode;
                keyEvent.SetControlDown(true);
                keyEvent.SetEventObject(focus);
                keyEvent.SetId(focus->GetId());
                return keyEvent;
            };
            wxKeyEvent charHookEvent = makeKeyEvent(wxEVT_CHAR_HOOK);
            if (focus->GetEventHandler()->ProcessEvent(charHookEvent)) //false: unhandled or skipped
                return;

            wxKeyEvent keyDownEvent = makeKeyEvent(wxEVT_KEY_DOWN);
            focus->GetEventHandler()->ProcessEvent(keyDownEvent);
        }, id);

    menuBar.Insert(pos, menuEdit, wxGetTranslation(L"&Edit"));

    macos::setNativeUndoRedoActions(menuEdit->GetHMenu(), 0 /*posUndo*/, 1 /*posRedo*/);
    macos::giveTextFieldsEditShortcuts();
    macos::nameImageButtonsForAccessibility(); //not about menus, but set up once per app here, too (F18)
    return *menuEdit;
}


struct MacShortcut
{
    wxMenuItem* item;
    const wchar_t* accel; //wxWidgets syntax, Ctrl = Cmd; empty: none
};

/*  macOS menu conventions (docs/MAC_TEST_REPORT.md, F9): "About FreeFileSync" and "Settings…" (macOS 13+) in the application menu,
    Cmd+Shift+S for Save As, and Cmd shortcuts in place of F-keys, which need the fn key on Mac keyboards. The F-key an item had
    keeps working through the window's wxEVT_CHAR_HOOK, as long as the item and its menu are enabled.  */
inline
void applyMacMenuConventions(wxMenuBar& menuBar, wxWindow& frame, const std::vector<MacShortcut>& shortcuts)
{
    auto setLabel = [&menuBar](int id, const wxString& label)
    {
        if (wxMenuItem* item = menuBar.FindItem(id))
            item->SetItemLabel(label);
        //wxOSX copies these labels into the application menu only when it installs the menu bar: set them there, too
        if (wxMenu* appleMenu = menuBar.OSXGetAppleMenu())
            if (wxMenuItem* item = appleMenu->FindItem(id))
                item->SetItemLabel(label);
    };
    //"About %s" is translated by wxWidgets' catalog (FreeFileSync/Source/localization_mac.h)
    setLabel(wxID_ABOUT, wxString::Format(wxGETTEXT_IN_CONTEXT("macOS menu item", "About %s"), wxTheApp->GetAppDisplayName()));

    if (menuBar.FindItem(wxID_PREFERENCES))
    {
        //the .lng files translate "&Preferences" only: most translations already are Apple's word for "Settings"
        const wxString prefs = _("&Preferences");
        setLabel(wxID_PREFERENCES, (prefs == L"&Preferences" ? wxString(L"Settings") : wxStripMenuCodes(prefs, wxStrip_Menu)) + L"\u2026\tCtrl+,");
    }

    if (wxMenuItem* item = menuBar.FindItem(wxID_SAVEAS))
        if (!item->GetAccel())
            item->SetItemLabel(item->GetItemLabel() + L"\tCtrl+Shift+S");

    std::vector<std::pair<int /*keyCode*/, wxMenuItem*>> functionKeys;
    for (const auto& [item, accel] : shortcuts)
    {
        if (const std::unique_ptr<wxAcceleratorEntry> oldAccel(item->GetAccel());
            oldAccel && oldAccel->GetFlags() == wxACCEL_NORMAL && WXK_F1 <= oldAccel->GetKeyCode() && oldAccel->GetKeyCode() <= WXK_F24)
            functionKeys.emplace_back(oldAccel->GetKeyCode(), item);

        item->SetItemLabel(item->GetItemLabel().BeforeFirst(L'\t') + (*accel ? L"\t" + wxString(accel) : wxString()));
    }

    if (!functionKeys.empty())
        frame.Bind(wxEVT_CHAR_HOOK, [&menuBar, functionKeys](wxKeyEvent& event)
        {
            if (!event.HasAnyModifiers())
                for (const auto& [keyCode, item] : functionKeys)
                    if (event.GetKeyCode() == keyCode)
                    {
                        //the menu bar's menu the item is in (wxOSX: top-level menus have a parent, too: the hidden root menu)
                        bool topEnabled = false; //disabled e.g. during comparison and synchronization
                        for (wxMenu* menu = item->GetMenu(); menu; menu = menu->GetParent())
                            for (size_t pos = 0; pos < menuBar.GetMenuCount(); ++pos)
                                if (menuBar.GetMenu(pos) == menu)
                                    topEnabled = menuBar.IsEnabledTop(pos);

                        if (topEnabled && item->IsEnabled())
                            item->GetMenu()->SendEvent(item->GetId());
                        return;
                    }
            event.Skip();
        });
}
#endif
}
