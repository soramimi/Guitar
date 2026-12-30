#ifndef THEME_H
#define THEME_H

#include <QIcon>
#include <QImage>
#include <QPalette>
#include <memory>
#include "TextEditorTheme.h"

class QStyle;

class AbstractTheme {
public:
	TextEditorThemePtr text_editor_theme;
	
	QColor diff_slider_normal_bg;
	QColor diff_slider_unknown_bg;
	QColor diff_slider_add_bg;
	QColor diff_slider_del_bg;
	QColor diff_slider_handle;

	AbstractTheme() = default;
	virtual ~AbstractTheme() = default;
	
	virtual QImage graphColorMap() = 0;

	virtual QIcon resource_clear_icon() = 0;
	virtual QPixmap resource_maximize_png() = 0;
	virtual QPixmap resource_menu_png() = 0;
};

using ThemePtr = std::shared_ptr<AbstractTheme>;

class LightTheme : public AbstractTheme {
public:
	LightTheme();
	QImage graphColorMap() override;
	QIcon resource_clear_icon() override;
	QPixmap resource_maximize_png() override;
	QPixmap resource_menu_png() override;
};
ThemePtr createLightTheme();

class DarkTheme : public AbstractTheme {
public:
	DarkTheme();
	QImage graphColorMap() override;
	QIcon resource_clear_icon() override;
	QPixmap resource_maximize_png() override;
	QPixmap resource_menu_png() override;
};
ThemePtr createDarkTheme();

#endif // THEME_H
