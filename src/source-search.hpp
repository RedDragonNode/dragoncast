/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <QAbstractButton>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <vector>

class QDialog;
class QLabel;
class QLineEdit;
class QListWidget;
class QScrollArea;
class SourceTileArea;

/* One existing source in the search results. The name is the one of OBS's own
 * tiles on purpose: OBS themes style them by this name, so both look alike. */
class SourceSelectButton : public QAbstractButton {
	Q_OBJECT

public:
	SourceSelectButton(const QString &name, const QString &sourceUuid, const QIcon &icon, QWidget *parent);

	QString Name() const { return accessibleName(); }
	const QString &SourceUuid() const { return uuid; }
	void SetThumbnail(const QImage &image);
	/* Takes padding and margin of the theme into account */
	QSize TileSize();

	bool thumbnailDone = false;

protected:
	void paintEvent(QPaintEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	void ApplyThemeMargins(const QSize &size);

	QString uuid;
	QLabel *image;
};

/* Search field for OBS's "add source" dialog: filters the existing sources and
 * scenes by name. With "recently created" it covers all of them, otherwise the
 * type chosen on the left. While the field is empty the dialog is unchanged. */
class SourceSearch : public QWidget {
	Q_OBJECT

public:
	/* nullptr if OBS's dialog does not look as expected */
	static SourceSearch *Install(QDialog *dialog);

	bool Active() const;
	/* The tiles the "add existing" button is about: found ones while
	 * searching, otherwise OBS's own */
	QList<QAbstractButton *> SelectedTiles() const;

protected:
	bool eventFilter(QObject *object, QEvent *event) override;

private:
	SourceSearch(QDialog *dialog, QWidget *parent);

	QString CurrentType() const; /* empty: all */
	void TypeChanged();
	void Filter();
	void BuildTiles();
	void TileClicked(SourceSelectButton *tile);
	void UpdateButton();
	void RenderNextThumbnail();

	QDialog *dialog;
	QListWidget *typeList;
	QAbstractButton *addButton;
	QWidget *existingArea;
	QWidget *noExisting;
	QLayout *existingLayout;
	QPointer<QLineEdit> field;
	QScrollArea *scroll;
	SourceTileArea *area;
	QLabel *nothingFound;
	QTimer thumbnailTimer;
	bool shown = false;
};
