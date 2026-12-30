#include "Theme.h"
#include <QApplication>
#include <QProxyStyle>
#include <QRgb>

// LightTheme

LightTheme::LightTheme()
{
	text_editor_theme = TextEditorTheme::Light();
	
	diff_slider_normal_bg = QColor(224, 224, 224);
	diff_slider_unknown_bg = QColor(208, 208, 208);
	diff_slider_add_bg = QColor(64, 192, 64);
	diff_slider_del_bg = QColor(240, 64, 64);
	diff_slider_handle = Qt::black;
}

QImage LightTheme::graphColorMap()
{
	QImage image;
	image.load(":/image/graphcolor-light.png");
	return image;
}

QIcon LightTheme::resource_clear_icon()
{
	return QIcon(":/image/clear.svg");
}

QPixmap LightTheme::resource_maximize_png()
{
	return QPixmap(":/image/maximize.png");
}

QPixmap LightTheme::resource_menu_png()
{
	return QPixmap(":/image/menu.png");
}

ThemePtr createLightTheme()
{
	return ThemePtr(new LightTheme);
}

// DarkTheme

DarkTheme::DarkTheme()
{
	text_editor_theme = TextEditorTheme::Dark();
	
	diff_slider_normal_bg = QColor(32, 32, 32);
	diff_slider_unknown_bg = QColor(0, 0, 0);
	diff_slider_add_bg = QColor(0, 144, 0);
	diff_slider_del_bg = QColor(160, 0, 0);
	diff_slider_handle = QColor(255, 255, 255);
}

QImage DarkTheme::graphColorMap()
{
	QImage image;
	image.load(":/image/graphcolor-dark.png");
	return image;
}

static QImage loadInvertedImage(QString const &path)
{
	QImage img(path);
	int w = img.width();
	int h = img.height();
	for (int y = 0; y < h; y++) {
		QRgb *p = (QRgb *)img.scanLine(y);
		for (int x = 0; x < w; x++) {
			int r = qRed(*p);
			int g = qGreen(*p);
			int b = qBlue(*p);
			int a = qAlpha(*p);
			*p = qRgba(255 - r, 255 - g, 255 - b, a);
			p++;
		}
	}
	return img;
}

QIcon DarkTheme::resource_clear_icon()
{
	return QIcon(":/image/clear.svg");
}

QPixmap DarkTheme::resource_maximize_png()
{
	QImage img = loadInvertedImage(":/image/maximize.png");
	return QPixmap::fromImage(img);
}

QPixmap DarkTheme::resource_menu_png()
{
	QImage img = loadInvertedImage(":/image/menu.png");
	return QPixmap::fromImage(img);
}

ThemePtr createDarkTheme()
{
	return ThemePtr(new DarkTheme);
}

