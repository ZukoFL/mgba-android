/* Everything the Qt interface needs to be usable with fingers on a small screen:
 *   - an on-screen pad and a row of quick action buttons next to the picture
 *   - an on-screen PC keyboard, so that every shortcut works
 *   - title bars, scrolling and automatic fitting for the windows
 * Compiled in when MGBA_TOUCH_UI is on, which it always is for Android. On a desktop
 * computer the same thing can be built to work on it without a phone.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <QString>

class QApplication;
class QWidget;

namespace QGBA {
class ActionMapper;
class ConfigController;
class Window;
}

namespace TouchUi {

// Must be the first thing that runs
void setupEnvironment();

// Must run before the QApplication is created
void preInit(QGBA::ConfigController& config);

// Must run after the QApplication has been created, before the main window
void init(QApplication& app);

// The central widget: the picture and the controls around it
QWidget* createConsoleArea(QGBA::Window* window);

// Puts the picture, the library or the save states in the middle of it
void setViewport(QWidget* widget);

// To be called before a tool window is shown for the first time
void prepareWindow(QWidget* widget);

// Adds the "Touch screen" sub menu
void addMenu(QGBA::Window* window, QGBA::ActionMapper& actions, const QString& parent);

// Where the files are that a PC has next to the program
QString dataDir();

// Ukrainian on Ukrainian phones, otherwise English
QString text(const char* english, const char* ukrainian);

}
