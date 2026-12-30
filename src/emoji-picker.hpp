/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

class QLineEdit;
class QPlainTextEdit;
class QToolButton;

/* Puts a smiley at the right end of a text field. It opens a list of emojis
 * with search, categories and the recently used ones; a click inserts the
 * emoji at the cursor. */
void AddEmojiPicker(QLineEdit *field);

/* The same for a field with several lines, which has no room for the smiley:
 * the button next to it opens the list */
void AddEmojiPicker(QPlainTextEdit *field, QToolButton *button, int maxLength);
