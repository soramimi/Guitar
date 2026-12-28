#include "DarkStyle.h"
#include "NinePatch.h"
#include "TraditionalWindowsStyleTreeControl.h"
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QInputDialog>
#include <QMessageBox>
#include <QPainterPath>
#include <QPalette>
#include <QProgressBar>
#include <QSvgRenderer>
#include <QTableWidget>
#include <algorithm>
#include <climits>
#include "darkstylehelper.i"

// #define THEME DarkStyle::Theme::Dark

#define MBI_NORMAL                  1
#define MBI_HOT                     2
#define MBI_PUSHED                  3
#define MBI_DISABLED                4

namespace {

const int windowsItemFrame        =  2; // menu item frame width
const int windowsItemHMargin      =  3; // menu item hor text margin
const int windowsItemVMargin      =  4; // menu item ver text margin
const int windowsArrowHMargin     =  6; // arrow horizontal margin
const int windowsRightBorder      = 15; // right border on windows

/**
 * @brief タブの外枠を描く
 * @param p
 * @param rect
 * @param palette
 */
void drawTabFrame(QPainter *p, const QRect &rect, const QPalette &palette)
{
	p->save();
	int x = rect.x();
	int y = rect.y();
	int w = rect.width();
	int h = rect.height();
	p->setClipRect(x, y, w, h);
	p->fillRect(x, y, w, h, palette.color(QPalette::Window));
	MyCommonStyleBase::drawShadedFrame(p, rect, palette, QStyle::State_Raised);
	p->restore();
}

/**
 * @brief チェックボックスの枠（凹んだ矩形）を描く
 * @param p
 * @param rect
 * @param palette
 * @param state
 */
inline void drawCheckBoxFrame(QPainter *p, QRect const &rect, QPalette const &palette, QStyle::State state)
{
	MyCommonStyleBase::drawShadedFrame(p, rect, palette, state);
}

/**
 * @brief MSDF画像をレンダリングする
 * @param msdfimage
 * @param size
 * @return
 */
QImage render_msdf_image(QImage const &msdfimage, QSize size)
{
	if (msdfimage.isNull()) return {};
	int w = size.width();
	int h = size.height();
	QImage src = msdfimage.convertToFormat(QImage::Format_RGBA8888);
	src = src.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	QImage dst(w, h, QImage::Format_Grayscale8);
	for (int y = 0; y < h; ++y) {
		uint8_t const *s = (uint8_t const *)src.constScanLine(y);
		uint8_t *d = (uint8_t *)dst.scanLine(y);
		for (int x = 0; x < w; ++x) {
			auto Median = [](uint8_t r, uint8_t g, uint8_t b) {
				if (r < g) {
					if (g < b) return g; // r < g < b
					else if (r < b) return b; // r < b <= g
					else return r; // b <= r <= g
				} else {
					if (r < b) return r; // g < r < b
					else if (g < b) return b; // g < b <= r
					else return g; // b <= g <= r
				}
			};
			uint8_t r = s[4 * x + 0];
			uint8_t g = s[4 * x + 1];
			uint8_t b = s[4 * x + 2];
			d[x] = Median(r, g, b) < 128 ? 0 : 255;
		}
	}
	return dst;
}


QString pixmapKey(const QString &name, const QString &role, const QSize &size, DarkStyle::Theme theme, const QColor &color)
{
	return QStringLiteral("QtDarkStyle:%1:%2:%3:%4x%5:%6")
		.arg(int(theme)).arg(name, role).arg(size.width()).arg(size.height()).arg(color.rgba());
}

QImage loadImage(QString const &path, QString const &role = QString())
{
	QImage image(path);
	image.setText("name", path);
	image.setText("role", role);
	return image;
}

/**
 * @brief Corrects the value based on window level, window width, and gamma.
 * @param v The input value to be corrected.
 * @param wl The window level.
 * @param ww The window width.
 * @param gamma The gamma correction factor.
 * @return The corrected value clamped between 0 and 255.
 */
inline int level_correct(int v, float wl, float ww, float gamma)
{
	float t = v;
	if (ww != 0) {
		t -= wl - 0.5 - ww / 2;
		t = t / ww;
		t = powf(t, gamma) * 255;
	}
	t = floorf(t + 0.5);
	return std::clamp((int)t, 0, 255);
}

QColor level_correct(QColor color, float wl, float ww, float gamma)
{
	int r = level_correct(color.red(), wl, ww, gamma);
	int g = level_correct(color.green(), wl, ww, gamma);
	int b = level_correct(color.blue(), wl, ww, gamma);
	return QColor(r, g, b, color.alpha());
}

inline QRgb blend_color(QRgb color1, QRgb color2, unsigned char ratio)
{
	int r = (qRed(color1) * (255 - ratio) + qRed(color2) * ratio) / 255;
	int g = (qGreen(color1) * (255 - ratio) + qGreen(color2) * ratio) / 255;
	int b = (qBlue(color1) * (255 - ratio) + qBlue(color2) * ratio) / 255;
	int a = (qAlpha(color1) * (255 - ratio) + qAlpha(color2) * ratio) / 255;
	r = std::clamp(r, 0, 255);
	g = std::clamp(g, 0, 255);
	b = std::clamp(b, 0, 255);
	a = std::clamp(a, 0, 255);
	return qRgba(r, g, b, a);
}

QRgb colorize(QRgb color, int level, int alpha)
{
	QRgb rgba;
	if (level < 128) {
		rgba = blend_color(qRgba(0, 0, 0, 255), color, level * 2);
	} else {
		rgba = blend_color(color, qRgba(255, 255, 255, 255), (level - 128) * 2);
	}
	rgba = qRgba(qRed(rgba), qGreen(rgba), qBlue(rgba), alpha);
	return rgba;
}

QRgb correct_brightness2(QRgb color, int light, int alpha)
{
	QRgb rgba;
	if (light < 128) {
		rgba = blend_color(qRgba(0, 0, 0, 255), color, light * 2);
	} else {
		rgba = blend_color(color, qRgba(255, 255, 255, 255), (light - 128) * 2);
	}
	rgba = qRgba(qRed(rgba), qGreen(rgba), qBlue(rgba), alpha);
	return rgba;
}

class LevelLUT {
private:
	int lut[256];
public:
	void setup(std::function<int (int)> calc)
	{
		for (int i = 0; i < 256; i++) {
			lut[i] = calc(i);
		}
	}
	int operator [] (int i)
	{
		return lut[i];
	}
};

class Lighten : public LevelLUT {
private:
	int lut[256];
public:
	Lighten()
	{
		setup([](int v){
			return 255 - (255 - v) * 192 / 256;
		});
	}
};

class LevelCorrect : public LevelLUT {
public:
	LevelCorrect(float wl, float ww, float gamma)
	{
		setup([wl, ww, gamma](int v){
			return level_correct(v, wl, ww, gamma);
		});
	}
};

} // namespace

// DarkStyle

// static const int TEXTURE_CACHE_SIZE = 100;

struct DarkStyle::Private {
	
	QColor theme_color;

	ScrollBarTextures hsb;
	ScrollBarTextures vsb;
	std::shared_ptr<QSvgRenderer> checkbox_checked_svg;
	std::shared_ptr<QSvgRenderer> checkbox_unchecked_svg;
	std::shared_ptr<QSvgRenderer> radiobutton_checked_svg;
	std::shared_ptr<QSvgRenderer> radiobutton_unchecked_svg;

	int scroll_bar_extent = -1;

	QImage button_normal;
	QImage button_press;

	QImage progress_horz;
	QImage progress_vert;

	TraditionalWindowsStyleTreeControl legacy_windows;

	bool dpi_scaling_enabled = true;

	QPalette palette;
};

DarkStyle::DarkStyle(Theme theme, QColor theme_color)
	: MyCommonStyle(theme)
	, m(new Private)
{
	updateTheme(theme_color);
}

DarkStyle::~DarkStyle()
{
	delete m;
}

// void DarkStyle::setTheme(Theme theme)
// {
// 	theme_ = theme;
// }


void DarkStyle::setDpiScalingEnabled(bool f)
{
	m->dpi_scaling_enabled = f;
}

QPalette DarkStyle::standardPalette() const
{
	return m->palette;
}

bool DarkStyle::isDpiScalingEnabled() const
{
	return m->dpi_scaling_enabled;
}

qreal DarkStyle::dpiScaled(qreal value, qreal dpi) const
{
	return DarkStyleHelper::dpiScaled(value, dpi);
}

qreal DarkStyle::dpiScaled(qreal value, const QPaintDevice *device) const
{
	return DarkStyleHelper::dpiScaled(value, device);
}

qreal DarkStyle::dpiScaled(qreal value, const QStyleOption *option) const
{
	return DarkStyleHelper::dpiScaled(value, option);
}

void DarkStyle::setThemeColor(QColor const &color)
{
	if (updateTheme(color) && QApplication::style() == this) {
		QApplication::setPalette(m->palette);
	}
}

QColor DarkStyle::themeColor() const
{
	return m->theme_color;
}

QColor DarkStyle::themeColor(int level, int alpha) const
{
	QColor c = level_correct(themeColor(), 128 + 255 - level, 255, 1.0);
	c.setAlpha(alpha);
	return c;
}

std::pair<QColor, QColor> DarkStyle::buttonColor(QStyle::State state) const
{
	bool pressed = (state & QStyle::State_Sunken);

	if (theme() == Theme::Dark) {
		if (pressed) {
			return { themeColor(96), themeColor(32) };
		} else {
			return { themeColor(128), themeColor(64) };
		}
	} else if (theme() == Theme::Light) {
		if (pressed) {
			return { themeColor(224), themeColor(144) };
		} else {
			return { themeColor(255), themeColor(160) };
		}
	}
	
	return {};
}

std::pair<QColor, QColor> DarkStyle::menuBorderColors() const
{
	return buttonColor(QStyle::State_Raised);
}

std::tuple<QColor, QColor> DarkStyle::sliderKnobColor() const
{
	if (theme() == Theme::Dark) {
		return { themeColor(160), themeColor(64) };
	} else if (theme() == Theme::Light) {
		return { themeColor(255), themeColor(128) };
	}
	
	return {};
}

static void correct_image_level(QImage *image, bool ninepatch, float wl, float ww, float gamma)
{
	LevelCorrect level_correct(wl, ww, gamma);
	int x1 = 0;
	int y1 = 0;
	int x2 = image->width();
	int y2 = image->height();
	if (ninepatch) {
		x1++;
		y1++;
		x2--;
		y2--;
	}
	*image = image->convertToFormat(QImage::Format_RGBA8888);
	for (int y = y1; y < y2; y++) {
		uint8_t *p = (uint8_t *)image->scanLine(y);
		for (int x = x1; x < x2; x++) {
			int r = p[x * 4 + 0];
			int g = p[x * 4 + 1];
			int b = p[x * 4 + 2];
			int a = p[x * 4 + 3];

			r = level_correct[r];
			g = level_correct[g];
			b = level_correct[b];

			p[x * 4 + 0] = r;
			p[x * 4 + 1] = g;
			p[x * 4 + 2] = b;
			p[x * 4 + 3] = a;
		}
	}
}

static void correct_image_level(ButtonImages *images, bool ninepatch, float wl, float ww, float gamma)
{
	correct_image_level(&images->im_normal, ninepatch, wl, ww, gamma);
	correct_image_level(&images->im_pressed, ninepatch, wl, ww, gamma);
}

void DarkStyle::setScrollBarExtent(int n)
{
	m->scroll_bar_extent = n;
}

QImage DarkStyle::colorizeImage(QImage image)
{
	int w = image.width();
	int h = image.height();
	if (w > 0 && h > 0) {
		QColor c = themeColor(128);
		QRgb rgb = c.rgb();
		Q_ASSERT(image.format() == QImage::Format_ARGB32);
		for (int y = 0; y < h; y++) {
			QRgb *p = reinterpret_cast<QRgb *>(image.scanLine(y));
			for (int x = 0; x < w; x++) {
				p[x] = colorize(rgb, qGray(p[x]), qAlpha(p[x]));
			}
		}
	}
	return image;
}

QImage DarkStyle::loadColorizedImage(QString const &path, QString const &role)
{
	QImage image = loadImage(path);
	image = colorizeImage(image);
	image.setText("name", path);
	image.setText("role", role);
	return image;
}

ButtonImages DarkStyle::generateButtonImages(QString const &path)
{
	QImage source = loadImage(path).convertToFormat(QImage::Format_ARGB32);
	ButtonImages buttons;
	int w = source.width();
	int h = source.height();
	if (w > 4 && h > 4) {
		QRgb rgb(0x808080);
		LevelCorrect level_correct(128, 255, 1.0);
		level_correct = LevelCorrect(128, 255, 1.0);
		rgb = themeColor(128).rgb();

		Lighten lighten;
		buttons.im_normal = source;
		buttons.im_pressed = source;
		w -= 4;
		h -= 4;
		for (int y = 0; y < h; y++) {
			QRgb *src1 = reinterpret_cast<QRgb *>(source.scanLine(y + 1));
			QRgb *src2 = reinterpret_cast<QRgb *>(source.scanLine(y + 2));
			QRgb *src3 = reinterpret_cast<QRgb *>(source.scanLine(y + 3));
			QRgb *dst0 = reinterpret_cast<QRgb *>(buttons.im_normal.scanLine(y + 2)) + 2;
			QRgb *dst1 = reinterpret_cast<QRgb *>(buttons.im_pressed.scanLine(y + 2)) + 2;
			for (int x = 0; x < w; x++) {
				int v = (int)qAlpha(src3[x + 3]) - (int)qAlpha(src1[x + 1]);
				v = (v + 256) / 2;
				int alpha = qAlpha(src2[x + 2]);
				dst0[x] = colorize(rgb, v, alpha);
				v = lighten[v];
				dst1[x] = colorize(rgb, v, alpha);
			}
		}
		buttons.im_normal.setText("name", source.text("name"));
		buttons.im_pressed.setText("name", source.text("name"));
		buttons.im_normal.setText("role", "normal");
		buttons.im_pressed.setText("role", "hover");
	}
	return buttons;
}

QImage DarkStyle::generateHoverImage(QImage const &source)
{
	QImage newimage;
	int w = source.width();
	int h = source.height();
	if (w > 2 && h > 2) {
		QColor c = themeColor(128);
		QRgb rgb = c.rgb();
		Lighten lighten;
		newimage = source;
		Q_ASSERT(newimage.format() == QImage::Format_ARGB32);
		w -= 2;
		h -= 2;
		for (int y = 0; y < h; y++) {
			QRgb *ptr = reinterpret_cast<QRgb *>(newimage.scanLine(y + 1)) + 1;
			for (int x = 0; x < w; x++) {
				int v = qGray(ptr[x]);
				v = lighten[v];
				ptr[x] = colorize(rgb, v, qAlpha(ptr[x]));
			}
		}
		newimage.setText("role", "hover");
	}
	return newimage;
}

void DarkStyle::loadImages()
{
	m->button_normal         = loadColorizedImage(QLatin1String(":/darktheme/button/button_normal.png"), QLatin1String("normal"));
	m->button_press          = loadColorizedImage(QLatin1String(":/darktheme/button/button_press.png"), QLatin1String("press"));

	m->hsb.sub_line          = generateButtonImages(QLatin1String(":/darktheme/hsb/hsb_sub_line.png"));
	m->hsb.add_line          = generateButtonImages(QLatin1String(":/darktheme/hsb/hsb_add_line.png"));
	m->hsb.page_bg           = loadColorizedImage(QLatin1String(":/darktheme/hsb/hsb_page_bg.png"));
	m->hsb.slider.im_normal  = loadColorizedImage(QLatin1String(":/darktheme/hsb/hsb_slider.png"));
	m->hsb.slider.im_pressed = generateHoverImage(m->hsb.slider.im_normal);

	m->vsb.sub_line          = generateButtonImages(QLatin1String(":/darktheme/vsb/vsb_sub_line.png"));
	m->vsb.add_line          = generateButtonImages(QLatin1String(":/darktheme/vsb/vsb_add_line.png"));
	m->vsb.page_bg           = loadColorizedImage(QLatin1String(":/darktheme/vsb/vsb_page_bg.png"));
	m->vsb.slider.im_normal  = loadColorizedImage(QLatin1String(":/darktheme/vsb/vsb_slider.png"));
	m->vsb.slider.im_pressed = generateHoverImage(m->vsb.slider.im_normal);

	m->progress_horz = loadImage(QLatin1String(":/darktheme/progress/horz.png"));
	m->progress_vert = loadImage(QLatin1String(":/darktheme/progress/vert.png"));

	if (theme() == Theme::Light) {
		float wl = 64;
		float ww = 255;
		float gamma = 0.9;

		correct_image_level(&m->button_normal          , true, wl, ww, gamma);
		correct_image_level(&m->button_press           , true, wl, ww, gamma);

		correct_image_level(&m->hsb.sub_line           , true, wl, ww, gamma);
		correct_image_level(&m->hsb.add_line           , true, wl, ww, gamma);
		correct_image_level(&m->hsb.page_bg            , true, wl, ww, gamma);
		correct_image_level(&m->hsb.slider.im_normal   , true, wl, ww, gamma);
		correct_image_level(&m->hsb.slider.im_pressed  , true, wl, ww, gamma);

		correct_image_level(&m->vsb.sub_line           , true, wl, ww, gamma);
		correct_image_level(&m->vsb.add_line           , true, wl, ww, gamma);
		correct_image_level(&m->vsb.page_bg            , true, wl, ww, gamma);
		correct_image_level(&m->vsb.slider.im_normal   , true, wl, ww, gamma);
		correct_image_level(&m->vsb.slider.im_pressed  , true, wl, ww, gamma);
	}

	m->checkbox_checked_svg = std::make_shared<QSvgRenderer>(QLatin1String(":/themes/checkbox_checked.svg"));
	m->checkbox_unchecked_svg = std::make_shared<QSvgRenderer>(QLatin1String(":/themes/checkbox_unchecked.svg"));
	m->radiobutton_checked_svg = std::make_shared<QSvgRenderer>(QLatin1String(":/themes/radiobutton_checked.svg"));
	m->radiobutton_unchecked_svg = std::make_shared<QSvgRenderer>(QLatin1String(":/themes/radiobutton_unchecked.svg"));
	if (!m->checkbox_checked_svg->isValid()) m->checkbox_checked_svg.reset();
	if (!m->checkbox_unchecked_svg->isValid()) m->checkbox_unchecked_svg.reset();
	if (!m->radiobutton_checked_svg->isValid()) m->radiobutton_checked_svg.reset();
	if (!m->radiobutton_unchecked_svg->isValid()) m->radiobutton_unchecked_svg.reset();
}

void DarkStyle::polish(QPalette &palette)
{
	// QApplication::setPalette() からも呼ばれるため、ここでは再生成しない。
	palette = m->palette;
}

bool DarkStyle::updateTheme(const QColor &color)
{
	const QColor next = color.isValid() ? color : QColor(Qt::white);
	if (next == m->theme_color) {
		return false;
	}
	m->theme_color = next;
	QPalette &palette = m->palette;
	if (theme() == Theme::Dark) {
		palette = QPalette(themeColor(64));
		palette.setColor(QPalette::All, QPalette::Window, themeColor(48));
		palette.setColor(QPalette::All, QPalette::Button, themeColor(48));
		palette.setColor(QPalette::All, QPalette::Base, Qt::black);
		palette.setColor(QPalette::All, QPalette::Highlight, Qt::black);
		palette.setColor(QPalette::All, QPalette::Text, Qt::white);
		palette.setColor(QPalette::All, QPalette::ButtonText, Qt::white);
		palette.setColor(QPalette::All, QPalette::HighlightedText, Qt::white);
		palette.setColor(QPalette::Disabled, QPalette::Text, themeColor(160));
		palette.setColor(QPalette::Disabled, QPalette::ButtonText, Qt::black);
#ifndef Q_OS_WIN
		palette.setColor(QPalette::ToolTipText, Qt::black); // ツールチップの文字色
#endif
	} else if (theme() == Theme::Light) {
		palette = QPalette(themeColor(192));
		palette.setColor(QPalette::All, QPalette::Window, themeColor(192));
		palette.setColor(QPalette::All, QPalette::Button, themeColor(192));
		palette.setColor(QPalette::All, QPalette::Base, themeColor(224));
		palette.setColor(QPalette::All, QPalette::Highlight, themeColor(224));
		palette.setColor(QPalette::All, QPalette::Text, Qt::black);
		palette.setColor(QPalette::All, QPalette::ButtonText, Qt::black);
		palette.setColor(QPalette::All, QPalette::HighlightedText, Qt::black);
		palette.setColor(QPalette::Disabled, QPalette::Text, themeColor(96));
		palette.setColor(QPalette::Disabled, QPalette::ButtonText,themeColor(96));
	}

	{
		auto [color_lite, color_dark] = buttonColor(QStyle::State_Raised);
		palette.setColor(QPalette::All, QPalette::Light, color_lite);
		palette.setColor(QPalette::All, QPalette::Shadow, color_dark);
	}

	palette.setColor(QPalette::Normal, QPalette::Highlight, selectionColor());

	loadImages();
	return true;
}

QPixmap DarkStyle::pixmapFromImage(const QImage &image, QSize size, QSize ninePatchSize) const
{
	if (image.isNull() || size.isEmpty()) {
		return {};
	}
	QString key = pixmapKey(image.text("name"), image.text("role"), size, theme(), themeColor());
	if (ninePatchSize.isValid()) {
		key += QStringLiteral(":9patch:%1x%2").arg(ninePatchSize.width()).arg(ninePatchSize.height());
	}

	QPixmap pm;
	if (QPixmapCache::find(key, &pm)) {
		return pm;
	}

	const QImage source = ninePatchSize.isValid()
		? createImageFromNinePatchImage(image, ninePatchSize.width(), ninePatchSize.height())
		: image;
	if (source.isNull()) {
		return {};
	}
	pm = QPixmap::fromImage(source.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
	QPixmapCache::insert(key, pm);
	return pm;
}

void DarkStyle::drawNinePatchImage(QPainter *p, const QImage &image, const QRect &r, int w, int h) const
{
	if (w > 0 && h > 0) {
		p->drawPixmap(r.topLeft(), pixmapFromImage(image, r.size(), QSize(w, h)));
	}
}

void DarkStyle::drawGutter(QPainter *p, const QRect &r) const
{
	int x = r.x();
	int y = r.y();
	int w = r.width();
	int h = r.height();
	auto [color_lite, color_dark] = menuBorderColors();
	if (w < h) {
		x += (w - 1) / 2;
		p->fillRect(x, y, 1, h, color_dark);
		p->fillRect(x + 1, y, 1, h, color_lite);
	} else if (w > h) {
		y += (h - 1) / 2;
		p->fillRect(x, y, w, 1, color_dark);
		p->fillRect(x, y + 1, w, 1, color_lite);
	}
}

void DarkStyle::drawSelectedItemFrame(QPainter *p, QRect rect, bool focus) const
{
	QColor color = focus ? selectionColor() : QColor(128, 128, 128);

	int x, y, w, h;
	x = rect.x();
	y = rect.y();
	w = rect.width();
	h = rect.height();

	QString key = QString::asprintf("selection_frame:%02x%02x%02x:%dx%d", color.red(), color.green(), color.blue(), w, h);

	QPixmap pixmap;
	if (!QPixmapCache::find(key, &pixmap)) {
		pixmap = QPixmap(w, h);
		pixmap.fill(Qt::transparent);
		QPainter pr(&pixmap);
		pr.setRenderHint(QPainter::Antialiasing);

		QColor pencolor = color;
		pencolor.setAlpha(128);
		pr.setPen(pencolor);
		pr.setBrush(Qt::NoBrush);

		QPainterPath path;
		path.addRoundedRect(1.5, 1.5, w - 1.5, h - 1.5, 3, 3);

		pr.drawPath(path);

		pr.setClipPath(path);

		int a = color.alpha();
		QColor color0 = color;
		QColor color1 = color;
		color0.setAlpha(128 * a / 255);
		color1.setAlpha(64 * a / 255);
		QLinearGradient gr(QPointF(0, 0), QPointF(0, h));
		gr.setColorAt(0, color0);
		gr.setColorAt(1, color1);
		QBrush br(gr);
		pr.fillRect(0, 0, w, h, br);

		pr.end();
		QPixmapCache::insert(key, pixmap);
	}

	p->drawPixmap(x, y, w, h, pixmap);
}

void DarkStyle::drawFocusFrame(QPainter *p, QRect const &rect, int margin) const
{
	p->save();
	p->setRenderHint(QPainter::Antialiasing);
	QColor color = selectionColor();
	p->setPen(color);
	p->setBrush(Qt::NoBrush);
	double m = margin + 0.5;
	p->drawRoundedRect(((QRectF)rect).adjusted(m, m, -m, -m), 3, 3);
	p->restore();
}

void DarkStyle::drawButton(QPainter *p, const QStyleOption *option, bool mac_margin) const
{
	QRect rect = option->rect;
	int w =	rect.width();
	int h = rect.height();

#ifdef Q_OS_MAC
	if (mac_margin) {
		int margin = pixelMetric(PM_ButtonMargin, option, nullptr);
		if (margin > 0) {
			int n = std::min(w, h);
			if (n > margin * 2) {
				n = (n - margin * 2) / 2;
				if (n > margin) n = margin;
				rect = rect.adjusted(n, n, -n, -n);
				w = rect.width();
				h = rect.height();
			}
		}
	}
#else
	(void)mac_margin;
#endif

	bool hover = (option->state & QStyle::State_MouseOver);
	bool pressed = (option->state & (State_Sunken | State_On));

	// ボタンの外枠
	{
		if (pressed) {
			drawNinePatchImage(p, m->button_press, rect, w, h);
		} else {
			drawNinePatchImage(p, m->button_normal, rect, w, h);
		}
	}
	if (QStyleOptionButton *o = qstyleoption_cast<QStyleOptionButton *>(const_cast<QStyleOption *>(option))) {
		if (o->features & QStyleOptionButton::DefaultButton) {
			drawFocusFrame(p, rect, 0);
		} else {
			// qDebug() << o->features;
		}
	}

	// ボタンの表面
	QPainterPath path;
	path.addRoundedRect(rect, 6, 6); // 角丸四角形のパス
	p->save();
	if (1) {
		p->setRenderHint(QPainter::Antialiasing);
		p->setClipPath(path);

		int x = rect.x();
		int y = rect.y();
		int w = rect.width();
		int h = rect.height();
		QColor color0, color1;
#ifdef Q_OS_MAC
		if (pressed) {
			color0 = Qt::black;
			color1 = Qt::black;
			color0.setAlpha(48);
			color1.setAlpha(144);
		} else {
			color0 = Qt::black;
			color1 = Qt::black;
			color0.setAlpha(32);
			color1.setAlpha(128);
		}
#else
		color0 = Qt::black;
		color1 = Qt::black;
		if (theme() == Theme::Dark) {
			if (pressed) {
				color0.setAlpha(16);
				color1.setAlpha(144);
			} else {
				color0.setAlpha(0);
				color1.setAlpha(128);
			}
		} else if (theme() == Theme::Light) {
			if (pressed) {
				color0.setAlpha(16);
				color1.setAlpha(64);
			} else {
				color0.setAlpha(0);
				color1.setAlpha(32);
			}
		}
#endif
		QLinearGradient gr(QPointF(x, y), QPointF(x, y + h));
		gr.setColorAt(0, color0);
		gr.setColorAt(1, color1);
		QBrush br(gr);
		p->fillRect(x, y, w, h, br);

		if (option->state & State_HasFocus) {
			drawFocusFrame(p, rect, 3);
		}
	}
	p->restore();
}

void DarkStyle::drawToolButton(QPainter *p, const QStyleOption *option) const
{
	p->save();

	{
		int x = option->rect.x();
		int y = option->rect.y();
		int w = option->rect.width();
		int h = option->rect.height();
		// qDebug() << QString::asprintf("%08x", option->state);
		if (option->state & State_Enabled) {
			auto [button_lite_color, button_dark_color] = buttonColor(option->state);
			QLinearGradient gr(QPointF(x, y), QPointF(x, y + h));
			gr.setColorAt(0, button_lite_color);
			gr.setColorAt(1, button_dark_color);
			QBrush br(gr);
			p->fillRect(x, y, w, h, br);
		} else {
			QColor color = option->palette.color(QPalette::Window);
			p->fillRect(x, y, w, h, color);
		}
		if (option->state & State_On) {
			QColor color = selectionColor();
			p->setPen(QPen(color, 2));
			p->setBrush(Qt::NoBrush);
			double margin = 1;
			QRect rect(x, y, w, h);
			p->drawRoundedRect(((QRectF)rect).adjusted(margin, margin, -margin, -margin), 3, 3);
		}
	}

	{
		QColor frame_lite_color;
		QColor frame_dark_color;

		if (theme() == Theme::Dark) {
			if (option->state & State_Raised) {
				frame_lite_color = themeColor(96);
				frame_dark_color = themeColor(32);
			} else if (option->state & State_Sunken) {
				frame_lite_color = themeColor(48);
				frame_dark_color = themeColor(48);
			}
		} else if (theme() == Theme::Light) {
			if (option->state & State_Raised) {
				frame_lite_color = themeColor(224);
				frame_dark_color = themeColor(160);
			} else if (option->state & State_Sunken) {
				frame_lite_color = themeColor(160);
				frame_dark_color = themeColor(160);
			}
		}
		drawFrame(p, option->rect, frame_lite_color, frame_dark_color);
	}

	p->restore();
}

void DarkStyle::drawMenuBarBG(QPainter *p, const QStyleOption *option, QWidget const *widget) const
{
	const QRect bar = widget ? widget->rect() : option->rect;
	int x = option->rect.x();
	int y = bar.y();
	int w = option->rect.width();
	int h = bar.height();

	QColor color_bg = option->palette.color(QPalette::Window);
	auto [color_lite, color_dark] = buttonColor(QStyle::State_Raised);

	QLinearGradient gradient;
	gradient.setStart(x, y);
	gradient.setFinalStop(x, y + h / 2.0);
	gradient.setColorAt(0, color_lite);
	gradient.setColorAt(1, color_bg);
	p->fillRect(x, y, w, h, gradient);
	p->fillRect(x, y + h - 1, w, 1, option->palette.color(QPalette::Dark));
}

static QRect sliderRect(const QStyleOption *option, const QWidget *widget)
{
	if (option && option->rect.isValid()) {
		return option->rect;
	}
	return widget ? widget->rect() : QRect();
}

int DarkStyle::pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const
{
	int val = -1;
	switch (metric) {
	case PM_SliderTickmarkOffset:
		val = 4;
		break;
	case PM_HeaderMargin:
	case PM_ToolTipLabelFrameWidth:
		val = 2;
		break;
	case PM_ButtonDefaultIndicator:
	case PM_ButtonShiftHorizontal:
	case PM_ButtonShiftVertical:
		val = 0;
		break;
	case PM_MessageBoxIconSize:
		val = 48;
		break;
	case PM_ListViewIconSize:
		val = 24;
		break;
	case PM_DialogButtonsSeparator: // deprecated
	case PM_ScrollBarSliderMin:
		val = 26;
		break;
	case PM_TitleBarHeight:
		val = 24;
		break;
	case PM_ScrollBarExtent:
		if (m->scroll_bar_extent > 0) {
			return m->scroll_bar_extent;
		}
		val = 16;
		break;
	case PM_SliderLength: {
		const QRect rect = sliderRect(option, widget);
		if (!rect.isValid()) {
			return Base::pixelMetric(metric, option, widget);
		}
		return std::min(rect.width(), rect.height()); // Do not dpi-scale
	}
	case PM_SliderThickness:
		val = 15;
		break;
	case PM_DockWidgetTitleMargin:
		val = 1;
		break;
	case PM_SpinBoxFrameWidth:
		val = 3;
		break;
	case PM_MenuVMargin:
	case PM_MenuHMargin:
	case PM_MenuPanelWidth:
		val = 0;
		break;
	case PM_MenuBarItemSpacing:
		val = 6;
		break;
	case PM_MenuBarVMargin:
	case PM_MenuBarHMargin:
	case PM_MenuBarPanelWidth:
		val = 0;
		break;
	case PM_ToolBarHandleExtent:
		val = 9;
		break;
	case PM_ToolBarItemSpacing:
		val = 1;
		break;
	case PM_ToolBarFrameWidth:
	case PM_ToolBarItemMargin:
		val = 2;
		break;
	case PM_SmallIconSize:
	case PM_ButtonIconSize:
		val = 16;
		break;
	case PM_DockWidgetTitleBarButtonMargin:
		val = 2;
		break;
	case PM_TitleBarButtonSize:
		val = 19;
		break;
	case PM_MaximumDragDistance:
		return -1; // Do not dpi-scale because the value is magic
	case PM_TabCloseIndicatorWidth:
	case PM_TabCloseIndicatorHeight:
		val = 20;
		break;
	case PM_TabBarTabVSpace:
		val = 12;
		break;
	case PM_TabBarTabOverlap:
		val = 1;
		break;
	case PM_TabBarBaseOverlap:
		val = 2;
		break;
	case PM_SubMenuOverlap:
		val = -1;
		break;
	case PM_DockWidgetHandleExtent:
	case PM_SplitterWidth:
		val = 4;
		break;
	case PM_IndicatorHeight:
	case PM_IndicatorWidth:
#ifdef Q_OS_WIN
		// val = 11;
		val = 14;
		break;
#endif
		// fallthru
	case PM_ExclusiveIndicatorHeight:
	case PM_ExclusiveIndicatorWidth:
		val = 16;
		break;
	case PM_ScrollView_ScrollBarSpacing:
		val = 0;
		break;
	case PM_ScrollView_ScrollBarOverlap:
		if (proxy()->styleHint(SH_ScrollBar_Transient, option, widget))
			return proxy()->pixelMetric(PM_ScrollBarExtent, option, widget);
		val = 0;
		break;
	case PM_DefaultFrameWidth:
		return 1; // Do not dpi-scale because the drawn frame is always exactly 1 pixel thick
	default:
		return Base::pixelMetric(metric, option, widget);
	}
	if (isDpiScalingEnabled()) {
		return dpiScaled(val, option);
	} else {
		return val;
	}
}

/**
 * @brief チェックボックスとラジオボタンの凹みの矩形を求める
 * @param option
 * @param widget
 * @param rect
 * @return
 */
QRect DarkStyle::indicatorRect(const QStyleOption *option, const QWidget *widget, QRect const &rect) const
{
	int w = proxy()->pixelMetric(PM_IndicatorWidth, option, widget);
	int h = proxy()->pixelMetric(PM_IndicatorHeight, option, widget);
	int x = rect.x();
	int y = rect.y();
	int extent = rect.height();
	if (extent > h) {
		y += (extent - h) / 2;
	}
	return {x, y, w, h};
}

QRect DarkStyle::subElementRect(SubElement r, const QStyleOption *opt, const QWidget *widget) const
{
	QRect rect = Base::subElementRect(r, opt, widget);
	if (r == SE_HeaderLabel) {
		const auto *header = qstyleoption_cast<const QStyleOptionHeader *>(opt);
		if (header && header->sortIndicator != QStyleOptionHeader::None) {
			const QRect arrow = Base::subElementRect(SE_HeaderArrow, opt, widget);
			const int gap = pixelMetric(PM_HeaderMargin, opt, widget);
			if (!(header->state & State_Horizontal)) {
				rect.setBottom(std::min(rect.bottom(), arrow.top() - gap - 1));
			} else if (header->direction == Qt::RightToLeft) {
				rect.setLeft(std::max(rect.left(), arrow.right() + gap + 1));
			} else {
				rect.setRight(std::min(rect.right(), arrow.left() - gap - 1));
			}
		}
	}
	return rect;
}
	
static int sliderPosition(const QStyleOptionSlider &slider, int value, int span)
{
	const qint64 range = qint64(slider.maximum) - slider.minimum;
	if (range <= INT_MAX) {
		return QStyle::sliderPositionFromValue(slider.minimum, slider.maximum, value, span, slider.upsideDown);
	}
	// Qt 5 では int の範囲を超える差を正しく変換できない。
	const qint64 offset = std::clamp(qint64(value) - slider.minimum, qint64(0), range);
	const qint64 distance = slider.upsideDown ? range - offset : offset;
	return int((distance * span + range / 2) / range);
}

QRect DarkStyle::subControlRect(ComplexControl cc, const QStyleOptionComplex *option, SubControl sc, const QWidget *widget) const
{
	if (cc == CC_Slider && sc == SC_SliderGroove) {
		return sliderRect(option, widget);
	}
	if (cc == CC_Slider && sc == SC_SliderHandle) {
		if (auto const *o = qstyleoption_cast<QStyleOptionSlider const *>(option)) {
			const QRect rect = sliderRect(o, widget);
			if (!rect.isValid()) {
				return {};
			}
			const int span = pixelMetric(PM_SliderLength, o, widget);
			const bool horizontal = o->orientation == Qt::Horizontal;
			const int length = horizontal ? rect.width() : rect.height();
			const int pos = sliderPosition(*o, o->sliderPosition, length - span);
			const QPoint offset = horizontal ? QPoint(pos, 0) : QPoint(0, pos);
			return QRect(rect.topLeft() + offset, QSize(span, span));
		}
	}
	if (cc == CC_GroupBox) {
		QRect ret;
		if (auto const *o = qstyleoption_cast<QStyleOptionGroupBox const *>(option)) {
			switch (sc) {
			case SC_GroupBoxFrame:
			case SC_GroupBoxContents:
				{
					int topMargin = 0;
					int topHeight = 0;
					int verticalAlignment = proxy()->styleHint(SH_GroupBox_TextLabelVerticalAlignment, o, widget);
#ifdef Q_OS_MACX
					verticalAlignment |= Qt::AlignVCenter;
#endif
					if (o->text.size() || (o->subControls & QStyle::SC_GroupBoxCheckBox)) {
						topHeight = o->fontMetrics.height();
						if (verticalAlignment & Qt::AlignVCenter) {
							topMargin = topHeight / 2;
						} else if (verticalAlignment & Qt::AlignTop) {
							topMargin = topHeight;
						}
					}

					QRect frameRect = o->rect;
					frameRect.setTop(topMargin);

					if (sc == SC_GroupBoxFrame) {
						ret = frameRect;
						break;
					}

					int frameWidth = 0;
					if ((o->features & QStyleOptionFrame::Flat) == 0) {
						frameWidth = proxy()->pixelMetric(PM_DefaultFrameWidth, o, widget);
					}
					ret = frameRect.adjusted(frameWidth, frameWidth + topHeight - topMargin, -frameWidth, -frameWidth);
				}
				break;
			case SC_GroupBoxCheckBox:
			case SC_GroupBoxLabel:
				{
					QFontMetrics fontMetrics = o->fontMetrics;
					int h = fontMetrics.height();
					int tw = fontMetrics.size(Qt::TextShowMnemonic, o->text + QLatin1Char(' ')).width();
					int marg = (o->features & QStyleOptionFrame::Flat) ? 0 : 8;
					ret = o->rect.adjusted(marg, 0, -marg, 0);
					ret.setHeight(h);

					int indicatorWidth = proxy()->pixelMetric(PM_IndicatorWidth, option, widget);
					int indicatorSpace = proxy()->pixelMetric(PM_CheckBoxLabelSpacing, option, widget) - 1;
					bool hasCheckBox = o->subControls & QStyle::SC_GroupBoxCheckBox;
					int checkBoxSize = hasCheckBox ? (indicatorWidth + indicatorSpace) : 0;

					// Adjusted rect for label + indicatorWidth + indicatorSpace
					QRect totalRect = alignedRect(o->direction, o->textAlignment, QSize(tw + checkBoxSize, h), ret);

					// Adjust totalRect if checkbox is set
					if (hasCheckBox) {
						bool ltr = o->direction == Qt::LeftToRight;
						int left = 0;
						// Adjust for check box
						if (sc == SC_GroupBoxCheckBox) {
							int indicatorHeight = proxy()->pixelMetric(PM_IndicatorHeight, option, widget);
							left = ltr ? totalRect.left() : (totalRect.right() - indicatorWidth);
							int top = totalRect.top() + qMax(0, fontMetrics.height() - indicatorHeight) / 2;
							totalRect.setRect(left, top, indicatorWidth, indicatorHeight);
							// Adjust for label
						} else {
							left = ltr ? (totalRect.left() + checkBoxSize - 2) : totalRect.left();
							totalRect.setRect(left, totalRect.top(), totalRect.width() - checkBoxSize, totalRect.height());
						}
					}
					ret = totalRect;
				}
				break;
			}
			return ret;
		}
	}
	return Base::subControlRect(cc, option, sc, widget);
}

int DarkStyle::styleHint(QStyle::StyleHint hint, const QStyleOption *option, const QWidget *widget, QStyleHintReturn *returnData) const
{
	switch (hint) {
	case SH_Slider_SnapToValue:
	case SH_PrintDialog_RightAlignButtons:
	case SH_FontDialog_SelectAssociatedText:
	case SH_MenuBar_AltKeyNavigation:
	case SH_Slider_StopMouseOverSlider:
	case SH_ScrollBar_MiddleClickAbsolutePosition:
	case SH_EtchDisabledText:
	case SH_TitleBar_AutoRaise:
	case SH_TitleBar_NoBorder:
	case SH_ItemView_ShowDecorationSelected:
	case SH_ItemView_ArrowKeysNavigateIntoChildren:
	case SH_ItemView_ChangeHighlightOnFocus:
	case SH_Menu_SupportsSections:
		return 1;

#if defined(QT_PLATFORM_UIKIT)
	case SH_ComboBox_UseNativePopup:
		return 1;
#endif

	case SH_ToolBox_SelectedPageTitleBold:
	case SH_ScrollView_FrameOnlyAroundContents:
	case SH_Menu_AllowActiveAndDisabled:
	case SH_MainWindow_SpaceBelowMenuBar:
	case SH_MessageBox_CenterButtons:
	case SH_RubberBand_Mask:
		return 0;

	case SH_ComboBox_Popup:
		if (const QStyleOptionComboBox *cmb = qstyleoption_cast<const QStyleOptionComboBox *>(option))
			return !cmb->editable;
		return 0;

	case SH_Table_GridLineColor:
		return option ? option->palette.window().color().darker(120).rgba() : 0;

	case SH_MessageBox_TextInteractionFlags:
		return Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse;
	case SH_Menu_SubMenuPopupDelay:
		return 225; // default from GtkMenu

	case SH_WindowFrame_Mask:
		if (!option || !option->rect.isValid()) {
			return 0;
		}
		if (QStyleHintReturnMask *mask = qstyleoption_cast<QStyleHintReturnMask *>(returnData)) {
			//left rounded corner
			mask->region = option->rect;
			mask->region -= QRect(option->rect.left(), option->rect.top(), 5, 1);
			mask->region -= QRect(option->rect.left(), option->rect.top() + 1, 3, 1);
			mask->region -= QRect(option->rect.left(), option->rect.top() + 2, 2, 1);
			mask->region -= QRect(option->rect.left(), option->rect.top() + 3, 1, 2);

			//right rounded corner
			mask->region -= QRect(option->rect.right() - 4, option->rect.top(), 5, 1);
			mask->region -= QRect(option->rect.right() - 2, option->rect.top() + 1, 3, 1);
			mask->region -= QRect(option->rect.right() - 1, option->rect.top() + 2, 2, 1);
			mask->region -= QRect(option->rect.right() , option->rect.top() + 3, 1, 2);
			return 1;
		}
		break;
	default:
		break;
	}
	return Base::styleHint(hint, option, widget, returnData);
}

void DarkStyle::drawItemText(QPainter *painter, const QRect &rect, int flags, const QPalette &pal, bool enabled, const QString &text, QPalette::ColorRole textRole) const
{
	MyCommonStyle<QCommonStyle>::drawItemText(painter, rect, flags, pal, enabled, text, textRole);
}

void DarkStyle::drawItemViewText(QPainter *p, const QStyleOptionViewItem *option, const QRect &rect) const
{
	if (rect.isEmpty()) {
		return;
	}
	bool enabled = (option->state & State_Enabled);
	p->save();
	p->setFont(option->font);
	const QString text = p->fontMetrics().elidedText(option->text, option->textElideMode, rect.width());
	drawItemText(p, rect, option->displayAlignment, option->palette, enabled, text, QPalette::Text);
	p->restore();
}

void DarkStyle::drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const
{
#ifndef Q_OS_MAC
	if (element == PE_FrameFocusRect) {
		drawFocusFrame(painter, option->rect, 0);
		return;
	}
#endif
	if (element == PE_IndicatorArrowDown) {
		switch (element) {
		case PE_IndicatorArrowUp:
		case PE_IndicatorArrowDown:
		case PE_IndicatorArrowRight:
		case PE_IndicatorArrowLeft:
			{
				if (option->rect.width() <= 1 || option->rect.height() <= 1) {
					break;
				}
				QRect r = option->rect.adjusted(-10, -10, 0, 10);
				int size = qMin(r.height(), r.width());
				QPixmap pixmap;
				if (1) {
					int border = size / 5;
					int sqsize = 2 * (size / 2);
					QImage image(sqsize, sqsize, QImage::Format_ARGB32_Premultiplied);
					image.fill(0);
					QPainter imagePainter(&image);

					QPolygon a;
					switch (element) {
					case PE_IndicatorArrowUp:
						a.setPoints(3, border, sqsize / 2,  sqsize / 2, border,  sqsize - border, sqsize / 2);
						break;
					case PE_IndicatorArrowDown:
						a.setPoints(3, border, sqsize / 2,  sqsize / 2, sqsize - border,  sqsize - border, sqsize / 2);
						break;
					case PE_IndicatorArrowRight:
						a.setPoints(3, sqsize - border, sqsize / 2,  sqsize / 2, border,  sqsize / 2, sqsize - border);
						break;
					case PE_IndicatorArrowLeft:
						a.setPoints(3, border, sqsize / 2,  sqsize / 2, border,  sqsize / 2, sqsize - border);
						break;
					default:
						break;
					}

					int bsx = 0;
					int bsy = 0;

					if (option->state & State_Sunken) {
						bsx = pixelMetric(PM_ButtonShiftHorizontal, option, widget);
						bsy = pixelMetric(PM_ButtonShiftVertical, option, widget);
					}

					QRect bounds = a.boundingRect();
					int sx = sqsize / 2 - bounds.center().x() - 1;
					int sy = sqsize / 2 - bounds.center().y() - 1;
					imagePainter.translate(sx + bsx, sy + bsy);
					imagePainter.setPen(option->palette.buttonText().color());
					imagePainter.setBrush(option->palette.buttonText());

					if (!(option->state & State_Enabled)) {
						imagePainter.translate(1, 1);
						imagePainter.setBrush(option->palette.light().color());
						imagePainter.setPen(option->palette.light().color());
						imagePainter.drawPolygon(a);
						imagePainter.translate(-1, -1);
						imagePainter.setBrush(option->palette.mid().color());
						imagePainter.setPen(option->palette.mid().color());
					}

					imagePainter.drawPolygon(a);
					imagePainter.end();
					pixmap = QPixmap::fromImage(image);
				}
				int xOffset = r.x() + (r.width() - size)/2;
				int yOffset = r.y() + (r.height() - size)/2;
				painter->drawPixmap(xOffset, yOffset, pixmap);
			}
		}
		return;
	}
	if (element == PE_PanelMenu) { // メニューの背景
		if (theme() == Theme::Dark) {
			QRect r = option->rect;
			drawFrame(painter, r, themeColor(10), themeColor(10));
			r = r.adjusted(1, 1, -1, -1);
			drawFrame(painter, r, themeColor(128), themeColor(64));
			r = r.adjusted(1, 1, -1, -1);
			painter->fillRect(r, themeColor(80));
		} else if (theme() == Theme::Light) {
			QRect r = option->rect;
			drawFrame(painter, r, themeColor(250), themeColor(10));
			r = r.adjusted(1, 1, -1, -1);
			drawFrame(painter, r, themeColor(255), themeColor(192));
			r = r.adjusted(1, 1, -1, -1);
			painter->fillRect(r, themeColor(250));
		}
		return;
	}
	if (element == PE_FrameMenu) {
		return;
	}
	if (element == PE_PanelButtonBevel) {
		drawButton(painter, option);
		return;
	}
	if (element == PE_PanelStatusBar) {
		painter->fillRect(option->rect, option->palette.color(QPalette::Window));
		return;
	}
	if (element == PE_FrameTabWidget) {
		if (auto const *o = qstyleoption_cast<QStyleOptionTabWidgetFrame const *>(option)) {
			int x = o->rect.x();
			int y = o->rect.y();
			int w = o->rect.width();
			int h = o->rect.height();
			drawTabFrame(painter, QRect(x, y, w, h), o->palette);
			return;
		}
	}
	if (element == PE_PanelLineEdit) {
		if (auto const *panel = qstyleoption_cast<QStyleOptionFrame const *>(option)) {
			bool focused = false;
			QColor color;
			color = option->palette.color(QPalette::Base);
			if (option->state & State_Enabled) {
				if (option->state & State_HasFocus) {
					focused = true;

				}
			} else {
				color = option->palette.color(QPalette::Window);
			}
			painter->fillRect(option->rect, color);
			if (panel->lineWidth > 0) {
				auto [bottomright, topleft] = buttonColor(QStyle::State_Raised);
				drawFrame(painter, option->rect, topleft, bottomright);
			}
			if (focused) {
				int y = option->rect.y() + option->rect.bottom() - 1;
				painter->fillRect(option->rect.x(), y, option->rect.width(), 1, selectionColor());
			}
		}
		return;
	}
	if (element == PE_FrameGroupBox) {
		painter->save();
		painter->setRenderHint(QPainter::Antialiasing);
		auto [lite, dark] = buttonColor(QStyle::State_Raised);
		QRectF r = option->rect;
		r = r.adjusted(1.5, 1.5, -0.5, -0.5);
		painter->setPen(lite);
		painter->drawRoundedRect(r, 5, 5);
		r = r.adjusted(-1, -1, -1, -1);
		painter->setPen(dark);
		painter->drawRoundedRect(r, 5, 5);
		painter->restore();
		return;
	}
	if (element == PE_PanelItemViewRow) {
		if (option->state & State_MouseOver) {
			// painter->fillRect(option->rect, option->palette.color(QPalette::Window).lighter(95));
		}
		return;
	}
	if (element == PE_PanelItemViewItem) {
		drawPrimitive(PE_PanelItemViewRow, option, painter, widget);
		if (const auto *item = qstyleoption_cast<const QStyleOptionViewItem *>(option)) {
			if (item->backgroundBrush.style() != Qt::NoBrush) {
				painter->save();
				painter->setBrushOrigin(item->rect.topLeft());
				painter->fillRect(item->rect, item->backgroundBrush);
				painter->restore();
			}
		}
		if (!(option->state & State_Selected) || option->rect.isEmpty()) {
			return;
		}

		QRect frame = option->rect;
		if (const auto *table = qobject_cast<const QTableView *>(widget)) {
			const QRect viewport = table->viewport()->rect();
			if (table->selectionBehavior() == QAbstractItemView::SelectRows) {
				frame.setLeft(viewport.left());
				frame.setRight(viewport.right());
			} else if (table->selectionBehavior() == QAbstractItemView::SelectColumns) {
				frame.setTop(viewport.top());
				frame.setBottom(viewport.bottom());
			}
		}
		painter->save();
		painter->setClipRect(option->rect, Qt::IntersectClip);
		drawSelectedItemFrame(painter, frame, widget && widget->hasFocus());
		painter->restore();
		return;
	}
	if (element == QStyle::PE_IndicatorBranch) {
		QColor bg = option->palette.color(QPalette::Base);
		painter->fillRect(option->rect, bg);

		if (m->legacy_windows.drawPrimitive(element, option, painter, widget)) {
			return;
		}
	}
	if (element == QStyle::PE_Widget) { // bg for messagebox
		const QDialogButtonBox *buttonBox = nullptr;

		if (qobject_cast<const QMessageBox *> (widget))
			buttonBox = widget->findChild<const QDialogButtonBox *>(QLatin1String("qt_msgbox_buttonbox"));
#ifndef QT_NO_INPUTDIALOG
		else if (qobject_cast<const QInputDialog *> (widget))
			buttonBox = widget->findChild<const QDialogButtonBox *>(QLatin1String("qt_inputdlg_buttonbox"));
#endif // QT_NO_INPUTDIALOG

		if (buttonBox) {
			int y = buttonBox->geometry().top();
			auto [lite, dark] = buttonColor(QStyle::State_Raised);
			QRect r(option->rect.x(), y, option->rect.width(), 1);
			painter->fillRect(r, lite);
			r.translate(0, -1);
			painter->fillRect(r, dark);
		}
		return;
	}
#ifndef Q_OS_WIN
	if (element == QStyle::PE_PanelTipLabel) {
		// ツールチップの背景パネル
		painter->fillRect(option->rect, QColor(255, 255, 192));
		drawFrame(painter, option->rect, Qt::black, Qt::black);
		return;
	}
#endif
	if (element == PE_IndicatorCheckBox || element == PE_IndicatorItemViewItemCheck) {
		const QRect rect = option->rect;
		if (rect.isEmpty()) {
			return;
		}
		const bool partial = option->state & State_NoChange;
		const bool checked = option->state & State_On;
		const auto &svg = checked && !partial ? m->checkbox_checked_svg : m->checkbox_unchecked_svg;
		painter->save();
		if (!(option->state & State_Enabled)) {
			painter->setOpacity(painter->opacity() * 0.5);
		} else if (option->state & State_Sunken) {
			painter->setOpacity(painter->opacity() * 0.8);
		}
		if (svg) {
			svg->render(painter, rect);
		}
		if (partial) {
			const QSize size(qMax(1, rect.width() * 5 / 8), qMax(1, rect.height() / 5));
			QRect dash(QPoint(), size);
			dash.moveCenter(rect.center());
			painter->fillRect(dash, selectionColor());
		}
		painter->restore();
		return;
	}
	if (element == PE_IndicatorRadioButton) {
		const bool checked = option->state & (State_Sunken | State_On);
		const auto &svg = checked ? m->radiobutton_checked_svg : m->radiobutton_unchecked_svg;
		if (svg) {
			svg->render(painter, option->rect);
		}
		return;
	}
	Base::drawPrimitive(element, option, painter, widget);
}

static QRect progressFillRect(const QStyleOptionProgressBar &bar)
{
	const qint64 range = qint64(bar.maximum) - bar.minimum;
	if (range <= 0 || bar.rect.isEmpty()) {
		return {};
	}
	const qint64 value = std::clamp(qint64(bar.progress) - bar.minimum, qint64(0), range);
	const bool horizontal = bar.state & QStyle::State_Horizontal;
	QRect rect = bar.rect;
	if (horizontal) {
		rect.setWidth(int(rect.width() * value / range));
		if (bar.invertedAppearance != (bar.direction == Qt::RightToLeft)) {
			rect.moveRight(bar.rect.right());
		}
	} else {
		rect.setHeight(int(rect.height() * value / range));
		if (!bar.invertedAppearance) {
			rect.moveBottom(bar.rect.bottom());
		}
	}
	return rect;
}

void DarkStyle::drawControl(ControlElement ce, const QStyleOption *option, QPainter *p, const QWidget *widget) const
{
	if (ce == CE_PushButtonBevel || ce == CE_PushButtonLabel) {
		if (const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option)) {
			if (ce == CE_PushButtonBevel && !(button->features & QStyleOptionButton::Flat)) {
				drawButton(p, button);
			}
			if (button->features & QStyleOptionButton::HasMenu) {
				const QRect contents = subElementRect(SE_PushButtonContents, button, widget);
				const int width = std::min(contents.width(), pixelMetric(PM_MenuButtonIndicator, button, widget));
				QStyleOptionButton part = *button;
				part.features &= ~QStyleOptionButton::HasMenu;
				if (ce == CE_PushButtonBevel) {
					part.rect = contents.adjusted(contents.width() - width, 0, 0, 0);
					part.rect = visualRect(button->direction, contents, part.rect);
					Base::drawPrimitive(PE_IndicatorArrowDown, &part, p, widget);
				} else {
					part.rect = visualRect(button->direction, contents, contents.adjusted(0, 0, -width, 0));
					p->save();
					p->setClipRect(part.rect, Qt::IntersectClip);
					Base::drawControl(CE_PushButtonLabel, &part, p, widget);
					p->restore();
				}
				return;
			}
		}
		if (ce == CE_PushButtonBevel) {
			return;
		}
	}

	bool disabled = !(option->state & State_Enabled);
#ifdef Q_OS_MAC
	if (ce == CE_ToolBar) {
		int x = option->rect.x();
		int y = option->rect.y();
		int w = option->rect.width();
		int h = option->rect.height();
		p->fillRect(x, y + h - 1, w, 1, themeColor(32));
		return;
	}
#endif
#ifdef Q_OS_LINUX
	if (ce == CE_ToolBar) {
		int x = option->rect.x();
		int y = option->rect.y();
		int w = option->rect.width();
		int h = option->rect.height();
		QColor color = option->palette.color(QPalette::Window);
		p->fillRect(x, y + h - 1, w, 1, color);
		return;
	}
	if (ce == CE_PushButtonLabel) {
		if (auto const *o = qstyleoption_cast<QStyleOptionButton const *>(option)) {
			QRect ir = o->rect;
			uint tf = Qt::AlignVCenter | Qt::TextShowMnemonic;
			QPoint buttonShift;

			if (option->state & State_Sunken) {
				buttonShift = QPoint(pixelMetric(PM_ButtonShiftHorizontal, option, widget), proxy()->pixelMetric(PM_ButtonShiftVertical, option, widget));
			}

			if (proxy()->styleHint(SH_UnderlineShortcut, o, widget)) {
				tf |= Qt::TextShowMnemonic;
			} else {
				tf |= Qt::TextHideMnemonic;
			}

			if (!o->icon.isNull()) {
				//Center both icon and text
				QPoint point;

				QIcon::Mode mode = o->state & State_Enabled ? QIcon::Normal : QIcon::Disabled;
				if (mode == QIcon::Normal && o->state & State_HasFocus) {
					mode = QIcon::Active;
				}

				QIcon::State state = QIcon::Off;

				if (o->state & State_On) {
					state = QIcon::On;
				}

				QPixmap pixmap = o->icon.pixmap(o->iconSize, mode, state);
				int w = pixmap.width();
				int h = pixmap.height();

				if (!o->text.isEmpty()) {
					w += o->fontMetrics.boundingRect(option->rect, tf, o->text).width() + 4;
				}

				point = QPoint(ir.x() + ir.width() / 2 - w / 2, ir.y() + ir.height() / 2 - h / 2);

				if (o->direction == Qt::RightToLeft) {
					point.rx() += pixmap.width();
				}

				p->drawPixmap(visualPos(o->direction, o->rect, point + buttonShift), pixmap);

				if (o->direction == Qt::RightToLeft) {
					ir.translate(-point.x() - 2, 0);
				} else {
					ir.translate(point.x() + pixmap.width() + 2, 0);
				}

				// left-align text if there is
				if (!o->text.isEmpty()) {
					tf |= Qt::AlignLeft;
				}

			} else {
				tf |= Qt::AlignHCenter;
			}

			ir.translate(buttonShift);

			drawItemText(p, ir, tf, option->palette, (o->state & State_Enabled), o->text, QPalette::ButtonText);
			return;
		}
	}
	if (ce == CE_RadioButton || ce == CE_CheckBox) {
		if (auto const *o = qstyleoption_cast<QStyleOptionButton const *>(option)) {
			bool isRadio = (ce == CE_RadioButton);
			QStyleOptionButton subopt = *o;
			subopt.rect = subElementRect(isRadio ? SE_RadioButtonIndicator : SE_CheckBoxIndicator, o, widget);
			proxy()->drawPrimitive(isRadio ? PE_IndicatorRadioButton : PE_IndicatorCheckBox, &subopt, p, widget);
			subopt.rect = subElementRect(isRadio ? SE_RadioButtonContents : SE_CheckBoxContents, o, widget);

			drawControl(isRadio ? CE_RadioButtonLabel : CE_CheckBoxLabel, &subopt, p, widget);

			if (o->state & State_HasFocus) {
				QStyleOptionFocusRect fropt;
				fropt.QStyleOption::operator=(*o);
				fropt.rect = subElementRect(isRadio ? SE_RadioButtonFocusRect : SE_CheckBoxFocusRect, o, widget);
				drawPrimitive(PE_FrameFocusRect, &fropt, p, widget);
			}
			return;
		}
	}
	if (ce == CE_RadioButtonLabel || ce == CE_CheckBoxLabel) {
		if (auto const *o = qstyleoption_cast<QStyleOptionButton const *>(option)) {
			uint alignment = visualAlignment(o->direction, Qt::AlignLeft | Qt::AlignVCenter);

			if (!styleHint(SH_UnderlineShortcut, o, widget)) {
				alignment |= Qt::TextHideMnemonic;
			}
			QPixmap pix;
			QRect textRect = o->rect;
			if (!o->icon.isNull()) {
				pix = o->icon.pixmap(o->iconSize, o->state & State_Enabled ? QIcon::Normal : QIcon::Disabled);
				drawItemPixmap(p, o->rect, alignment, pix);
				if (o->direction == Qt::RightToLeft) {
					textRect.setRight(textRect.right() - o->iconSize.width() - 4);
				} else {
					textRect.setLeft(textRect.left() + o->iconSize.width() + 4);
				}
			}
			if (!o->text.isEmpty()){
				drawItemText(p, textRect, alignment | Qt::TextShowMnemonic, o->palette, o->state & State_Enabled, o->text, QPalette::ButtonText);
			}
			return;
		}
	}
	if (ce == CE_ComboBoxLabel) {
		if (auto const *o = qstyleoption_cast<QStyleOptionComboBox const *>(option)) {
			QRect editRect = subControlRect(CC_ComboBox, o, SC_ComboBoxEditField, widget);

			uint alignment = Qt::AlignLeft | Qt::AlignVCenter;

			if (!styleHint(SH_UnderlineShortcut, o, widget)) {
				alignment |= Qt::TextHideMnemonic;
			}
			QPixmap pix;
			QRect iconRect(editRect);
			QIcon icon = o->currentIcon;
			QString text = o->currentText;
			if (!icon.isNull()) {
				pix = icon.pixmap(o->iconSize, o->state & State_Enabled ? QIcon::Normal : QIcon::Disabled);
				drawItemPixmap(p, iconRect, alignment, pix);
				if (o->direction == Qt::RightToLeft) {
					editRect.setRight(editRect.right() - o->iconSize.width() - 4);
				} else {
					editRect.setLeft(editRect.left() + o->iconSize.width() + 4);
				}
			}
			if (!text.isEmpty()){
				drawItemText(p, editRect, alignment, o->palette, o->state & State_Enabled, text, QPalette::ButtonText);
			}
			return;
		}
	}
#endif
	if (ce == CE_ShapedFrame) {
		if (auto const *o = qstyleoption_cast<QStyleOptionFrame const *>(option)) {
			int lw = o->lineWidth;
			if (lw > 0) {
				QRect r = o->rect;
				auto [color_lite, color_dark] = buttonColor(QStyle::State_Raised);
				if (o->frameShape == QFrame::Panel || o->frameShape == QFrame::HLine || o->frameShape == QFrame::VLine) {
					if (o->state & (State_Sunken | State_Raised)) {
						if (r.width() < r.height()) {
							if (r.width() > 2) {
								r.adjust(0, 0, -1, 0);
							}
						} else {
							if (r.height() > 2) {
								r.adjust(0, 0, 0, -1);
							}
						}
						int x = r.x();
						int y = r.y();
						int w = r.width();
						int h = r.height();
						QColor color_topleft     = color_dark;//o->palette.color(QPalette::Dark);
						QColor color_bottomright = color_lite;//o->palette.color(QPalette::Light);
						if (o->state & State_Raised) {
							std::swap(color_topleft, color_bottomright);
						}
						int t = lw;
						if (o->frameShape == QFrame::HLine) {
							y = h / 2 - t;
							h = t * 2;
						} else if (o->frameShape == QFrame::VLine) {
							x = w / 2 - t;
							w = t * 2;
						}
						p->fillRect(x, y, w - t, t, color_topleft);
						p->fillRect(x, y + t, t, h - t, color_topleft);
						p->fillRect(x + w - t, y, t, h - t, color_bottomright);
						p->fillRect(x + t, y + h - t, w - t, t, color_bottomright);
					} else {
						if (r.width() < r.height()) {
							if (lw < r.width()) {
								r = QRect(r.x() + (r.width() - lw) / 2, r.y(), lw, r.height());
							}
						} else {
							if (lw < r.height()) {
								r = QRect(r.x(), r.y() + (r.height() - lw) / 2, r.width(), lw);
							}
						}
						int x = r.x();
						int y = r.y();
						int w = r.width();
						int h = r.height();
						QColor color = color_dark;//o->palette.color(QPalette::Shadow);
						p->fillRect(x, y, w, h, color);
					}
				} else if (o->frameShape == QFrame::Box) {
					int x = r.x();
					int y = r.y();
					int w = r.width();
					int h = r.height();
					if (w > 1) w--;
					if (h > 1) h--;
					QColor color_topleft     = color_dark;//o->palette.color(QPalette::Dark);
					QColor color_bottomright = color_lite;//o->palette.color(QPalette::Light);
					if (o->state & State_Raised) {
						std::swap(color_topleft, color_bottomright);
					}
					drawFrame(p, x + 1, y + 1, w, h, color_bottomright, color_bottomright);
					drawFrame(p, x, y, w, h, color_topleft, color_topleft);
				} else if (o->frameShape == QFrame::StyledPanel) {
					QColor color = o->palette.color(QPalette::Midlight);
					int x = r.x();
					int y = r.y();
					int w = r.width();
					int h = r.height();
					drawFrame(p, x, y, w, h, color, color);
				}
			}
		}
		return;
	}
	if (ce == CE_MenuBarEmptyArea) {
		drawMenuBarBG(p, option, widget);
		return;
	}
	if (ce == CE_MenuBarItem) {
		drawMenuBarBG(p, option, widget);
		if (option->state & State_Selected) {
			drawSelectedItemFrame(p, option->rect, true);
		}
		if (auto const *o = qstyleoption_cast<QStyleOptionMenuItem const *>(option)) {
			QPalette::ColorRole textRole = disabled ? QPalette::Text : QPalette::ButtonText;
			QPixmap pix = o->icon.pixmap(pixelMetric(PM_SmallIconSize, option, widget), QIcon::Normal);
			uint alignment = Qt::AlignCenter | Qt::TextShowMnemonic | Qt::TextDontClip | Qt::TextSingleLine;
			if (!styleHint(SH_UnderlineShortcut, o, widget)) {
				alignment |= Qt::TextHideMnemonic;
			}
			if (!pix.isNull()) {
				drawItemPixmap(p, o->rect, alignment, pix);
			} else {
				drawItemText(p, o->rect, alignment, o->palette, o->state & State_Enabled, o->text, textRole);
			}
		}
		return;
	}
	if (ce == CE_MenuEmptyArea) {
		return;
	}
	if (ce == CE_MenuItem) {
		if (auto const *o = qstyleoption_cast<QStyleOptionMenuItem const *>(option)) {
#ifdef Q_OS_MAC
			int checkcol = 15;
#else
			// windows always has a check column, regardless whether we have an icon or not
			int checkcol = 25;// / QWindowsXPStylePrivate::devicePixelRatio(widget);
#endif
			const int gutterWidth = 3;// / QWindowsXPStylePrivate::devicePixelRatio(widget);
			QRect rect = option->rect;

			bool ignoreCheckMark = false;
			if (qobject_cast<const QComboBox*>(widget)) {
				{ // bg
					int x = option->rect.x();
					int y = option->rect.y();
					int w = option->rect.width();
					int h = option->rect.height();
					p->fillRect(x, y, w, h, option->palette.color(QPalette::Light));
				}
				ignoreCheckMark = true; //ignore the checkmarks provided by the QComboMenuDelegate
			}

			//draw vertical menu line
			if (option->direction == Qt::LeftToRight) {
				checkcol += rect.x();
			}

			int x, y, w, h;
			o->rect.getRect(&x, &y, &w, &h);
			int tab = 0;//o->tabWidth;
			bool disabled = !(o->state & State_Enabled);
			bool checkable = (o->checkType != QStyleOptionMenuItem::NotCheckable);
			bool checked = checkable && o->checked;
			bool selected = o->state & State_Selected;

			if (o->menuItemType == QStyleOptionMenuItem::Separator) {
				QRect r = option->rect.adjusted(2, 0, -2, 0);
				drawGutter(p, r);
				return;
			}

#ifdef Q_OS_MAC
			//			qDebug() << pixelMetric(PM_SmallIconSize, option, widget);
			QRect vCheckRect = visualRect(option->direction, o->rect, QRect(o->rect.x(), o->rect.y(), 20 - (gutterWidth + o->rect.x()), o->rect.height()));
#else
			QRect vCheckRect = visualRect(option->direction, o->rect, QRect(o->rect.x(), o->rect.y(), checkcol - (gutterWidth + o->rect.x()), o->rect.height()));
#endif

			if (selected) {
				drawSelectedItemFrame(p, option->rect, true);
			}

			int xm = windowsItemFrame + checkcol + windowsItemHMargin + (gutterWidth - o->rect.x()) - 1;
			int xpos = o->rect.x() + xm;

			if (checkable && !ignoreCheckMark) {
				const qreal boxMargin = 3.5;
				const qreal boxWidth = checkcol - 2 * boxMargin;
				const int checkColHOffset = windowsItemHMargin + windowsItemFrame - 1;
#ifdef Q_OS_MAC
				QRectF checkRectF(0, option->rect.y(), xpos, option->rect.height());
				QRect checkRect = checkRectF.toRect();
				checkRect.setWidth(checkRect.height());
				checkRect.adjust(windowsItemFrame + (xpos - windowsItemFrame - checkRect.width()) / 2, 0, 0, 0);
#else
				QRectF checkRectF(option->rect.left() + boxMargin + checkColHOffset, option->rect.center().y() - boxWidth / 2 + 1, boxWidth, boxWidth);
				QRect checkRect = checkRectF.toRect();
				checkRect.setWidth(checkRect.height());
#endif
				int extent = p->fontMetrics().ascent();

				QStyleOptionButton box;
				box.QStyleOption::operator=(*option);
				box.rect = QRect(checkRect.x() + (checkRect.width() - extent) / 2, checkRect.y() + (checkRect.height() - extent) / 2, extent, extent);
				if (checked) {
					box.state |= State_On;
				}
				drawPrimitive(PE_IndicatorCheckBox, &box, p, widget);
			}

			if (!ignoreCheckMark) {
				if (!o->icon.isNull()) {
					QIcon::Mode mode = disabled ? QIcon::Disabled : QIcon::Normal;
					if (selected && !disabled) {
						mode = QIcon::Active;
					}
					QPixmap pixmap;
					if (checked) {
						pixmap = o->icon.pixmap(pixelMetric(PM_SmallIconSize, option, widget), mode, QIcon::On);
					} else {
						pixmap = o->icon.pixmap(pixelMetric(PM_SmallIconSize, option, widget), mode);
					}
					double dpr = pixmap.devicePixelRatio();
					if (dpr > 0) {
						const int pixw = int(pixmap.width() / dpr);
						const int pixh = int(pixmap.height() / dpr);
#ifdef Q_OS_MAC
						QRect pmr(xpos, vCheckRect.y() + (vCheckRect.height() - pixh) / 2, pixw, pixh);
						p->setPen(o->palette.text().color());
						p->drawPixmap(pmr.topLeft(), pixmap);
						xpos += pmr.width() + 4;
#else
						QRect pmr(0, 0, pixw, pixh);
						pmr.moveCenter(vCheckRect.center());
						p->setPen(o->palette.text().color());
						p->drawPixmap(pmr.topLeft(), pixmap);
#endif
					}
				}
			}

			p->setPen(o->palette.buttonText().color());

			const QColor textColor = o->palette.text().color();
			if (disabled) {
				p->setPen(textColor);
			}

			QRect textRect(xpos, y + windowsItemVMargin, w - xm - windowsRightBorder - tab + 1, h - 2 * windowsItemVMargin);
			QRect vTextRect = visualRect(option->direction, o->rect, textRect);
			QString s = o->text;
			if (!s.isEmpty()) {    // draw text
				p->save();
				int t = s.indexOf(QLatin1Char('\t'));
				int text_flags = Qt::AlignVCenter | Qt::TextShowMnemonic | Qt::TextDontClip | Qt::TextSingleLine;
				if (!styleHint(SH_UnderlineShortcut, o, widget)) {
					text_flags |= Qt::TextHideMnemonic;
				}
				if (t >= 0) {
					p->drawText(vTextRect, text_flags | Qt::AlignRight, s.mid(t + 1));
					s = s.left(t);
				}
				QFont font = o->font;
				if (o->menuItemType == QStyleOptionMenuItem::DefaultItem) {
					font.setBold(true);
				}
				p->setFont(font);
				p->setPen(textColor);
				p->drawText(vTextRect, text_flags | Qt::AlignLeft, s.left(t)); //@
				p->restore();
			}
			if (o->menuItemType == QStyleOptionMenuItem::SubMenu) {// draw sub menu arrow
				int dim = (h - 2 * windowsItemFrame) / 2;
				PrimitiveElement arrow;
				arrow = (option->direction == Qt::RightToLeft) ? PE_IndicatorArrowLeft : PE_IndicatorArrowRight;
				xpos = x + w - windowsArrowHMargin - windowsItemFrame - dim;
				QRect  vSubMenuRect = visualRect(option->direction, o->rect, QRect(xpos, y + h / 2 - dim / 2, dim, dim));
				QStyleOptionMenuItem newMI = *o;
				newMI.rect = vSubMenuRect;
				newMI.state = disabled ? State_None : State_Enabled;
				drawPrimitive(arrow, &newMI, p, widget);
			}
		}
		return;
	}
	if (ce == CE_TabBarTabShape) {
#ifdef Q_OS_MAC
		if (auto const *o = qstyleoption_cast<QStyleOptionTab const *>(option)) {
			drawButton(p, option, false);
			bool selected = o->state & State_Selected;
			if (selected) {
				drawSelectedItemFrame(p, o->rect.adjusted(0, 0, -2, -2), widget);
			}
			return;
		}
#else
		if (auto const *o = qstyleoption_cast<QStyleOptionTab const *>(option)) {
			bool rtlHorTabs = (o->direction == Qt::RightToLeft && (o->shape == QTabBar::RoundedNorth || o->shape == QTabBar::RoundedSouth));
			bool selected = o->state & State_Selected;
			bool lastTab = ((!rtlHorTabs && o->position == QStyleOptionTab::End) || (rtlHorTabs && o->position == QStyleOptionTab::Beginning));
			bool firstTab = ((!rtlHorTabs && o->position == QStyleOptionTab::Beginning) || (rtlHorTabs && o->position == QStyleOptionTab::End));
			bool onlyOne = o->position == QStyleOptionTab::OnlyOneTab;
			bool previousSelected = ((!rtlHorTabs && o->selectedPosition == QStyleOptionTab::PreviousIsSelected) || (rtlHorTabs && o->selectedPosition == QStyleOptionTab::NextIsSelected));
			bool nextSelected = ((!rtlHorTabs && o->selectedPosition == QStyleOptionTab::NextIsSelected) || (rtlHorTabs && o->selectedPosition == QStyleOptionTab::PreviousIsSelected));
			int tabBarAlignment = proxy()->styleHint(SH_TabBar_Alignment, o, widget);
			bool leftAligned = (!rtlHorTabs && tabBarAlignment == Qt::AlignLeft) || (rtlHorTabs && tabBarAlignment == Qt::AlignRight);
			bool rightAligned = (!rtlHorTabs && tabBarAlignment == Qt::AlignRight) || (rtlHorTabs && tabBarAlignment == Qt::AlignLeft);

			//			const int borderThinkness = 1;//proxy()->pixelMetric(PM_TabBarBaseOverlap, o, widget);

			QColor light = o->palette.light().color();
			QColor shadow = o->palette.shadow().color();
			QRect r2(option->rect);
			int x1 = r2.left();
			int x2 = r2.right();
			int y1 = r2.top();
			int y2 = r2.bottom();
			const bool visible1 = firstTab || selected || onlyOne || !previousSelected;
			const bool visible2 = lastTab || selected || onlyOne || !nextSelected;
			const int adjust1 = 1 + (((onlyOne || firstTab) && selected && leftAligned) ? 0 : 1);
			const int adjust2 = 1 + (((onlyOne || lastTab) && selected && rightAligned) ? 0 : 1);
			QPen penLight(light, 1);
			QPen penShadow(shadow, 1);
			switch (o->shape) {
			default:
				Base::drawControl(ce, o, p, widget);
				break;
			case QTabBar::RoundedNorth:
				{
					if (selected) {
						y2 += 1;
					} else {
						y1 += 2;
						if (onlyOne || firstTab) x1++;
						if (onlyOne || lastTab)  x2--;
					}


					// tab panel bg
					{
						QRect r(x1 + 1, y1 + 1, (x2 - x1) - 1, (y2 - y1) - 2);
						if (!selected) {
							r.adjust(0, 0, 0, -1);
						}
						p->fillRect(r, o->palette.window());
					}
					// Left
					if (visible1) {
						p->setPen(penLight);
						p->drawLine(x1, y1 + 2, x1, y2 - adjust1);
						p->drawPoint(x1 + 1, y1 + 1);
					}
					// Top
					{
						int beg = x1;
						int end = x2;
						if (!previousSelected) beg += 2;
						if (!nextSelected) end -= 2;
						p->setPen(penLight);
						p->drawLine(beg, y1, end, y1);
					}
					// Right
					if (visible2) {
						p->setPen(penShadow);
						p->drawLine(x2, y1 + 2, x2, y2 - adjust2);
						p->drawPoint(x2 - 1, y1 + 1);
					}
				}
				break;
			case QTabBar::RoundedWest:
				{
					if (selected) {
						x2 += 1;
					} else {
						x1 += 2;
						if (onlyOne || firstTab) y1++;
						if (onlyOne || lastTab)  y2--;
					}

					// tab panel bg
					{
						QRect r(x1 + 1, y1 + 1, (x2 - x1) - 2, (y2 - y1) - 1);
						if (!selected) {
							r.adjust(0, 0, -1, 0);
						}
						p->fillRect(r, o->palette.window());
					}
					// Top
					if (visible1) {
						p->setPen(penLight);
						p->drawLine(x1 + 2, y1, x2 - adjust1, y1);
						p->drawPoint(x1 + 1, y1 + 1);
					}
					// Left
					{
						int beg = y1;
						int end = y2;
						if (!previousSelected) beg += 2;
						if (!nextSelected) end -= 2;
						p->setPen(penLight);
						p->drawLine(x1, beg, x1, end);
					}
					// Bottom
					if (visible2) {
						p->setPen(penShadow);
						p->drawLine(x1 + 2, y2, x2 - adjust2, y2);
						p->drawPoint(x1 + 1, y2 - 1);
					}
				}
				break;
			case QTabBar::RoundedSouth:
				{
					if (selected) {
						y1 -= 1;
					} else {
						y2 -= 2;
						if (onlyOne || firstTab) x1++;
						if (onlyOne || lastTab)  x2--;
					}

					// tab panel bg
					{
						QRect r(x1 + 1, y1 + 2, (x2 - x1) - 1, (y2 - y1) - 1);
						if (!selected) {
							r.adjust(0, 1, 0, 0);
						}
						p->fillRect(r, o->palette.window());
					}

					// Left
					if (visible1) {
						p->setPen(penLight);
						p->drawLine(x1, y2 - 2, x1, y1 + adjust1);
						p->drawPoint(x1 + 1, y2 - 1);
					}
					// Bottom
					{
						int beg = x1;
						int end = x2;
						if (!previousSelected) beg += 2;
						if (!nextSelected) end -= 2;
						p->setPen(penShadow);
						p->drawLine(beg, y2, end, y2);
					}
					// Right
					if (visible2) {
						p->setPen(penShadow);
						p->drawLine(x2, y2 - 2, x2, y1 + adjust2);
						p->drawPoint(x2 - 1, y2 - 1);
					}
				}
				break;
			case QTabBar::RoundedEast:
				{
					if (selected) {
						x1 -= 1;
					} else {
						x2 -= 2;
						if (onlyOne || firstTab) y1++;
						if (onlyOne || lastTab)  y2--;
					}

					// tab panel bg
					{
						QRect r(x1 + 2, y1 + 1, (x2 - x1) - 1, (y2 - y1) - 1);
						if (!selected) {
							r.adjust(1, 0, 0, 0);
						}
						p->fillRect(r, o->palette.window());
					}
					// Top
					if (visible1) {
						p->setPen(penLight);
						p->drawLine(x2 - 2, y1, x1 + adjust1, y1);
						p->drawPoint(x2 - 1, y1 + 1);
					}
					// Right
					{
						int beg = y1;
						int end = y2;
						if (!previousSelected) beg += 2;
						if (!nextSelected) end -= 2;
						p->setPen(penShadow);
						p->drawLine(x2, beg, x2, end);
					}
					// Bottom
					if (visible2) {
						p->setPen(penShadow);
						p->drawLine(x2 - 2, y2, x1 + adjust2, y2);
						p->drawPoint(x2 - 1, y2 - 1);
					}
				}
				break;
			}
		}
#endif
		return;
	}
	if (ce == CE_ProgressBarLabel) {
		const auto *bar = qstyleoption_cast<const QStyleOptionProgressBar *>(option);
		if (!bar || !bar->textVisible || bar->text.isEmpty()) {
			return;
		}
		const QRect fill = progressFillRect(*bar);
		auto drawLabel = [&](const QRegion &clip, const QColor &color) {
			if (clip.isEmpty()) {
				return;
			}
			p->save();
			p->setClipRegion(clip, Qt::IntersectClip);
			QRect rect = bar->rect;
			if (!(bar->state & State_Horizontal)) {
				p->translate(rect.topLeft());
				if (bar->bottomToTop) {
					p->translate(0, rect.height());
					p->rotate(-90);
				} else {
					p->translate(rect.width(), 0);
					p->rotate(90);
				}
				rect = QRect(QPoint(), rect.size().transposed());
			}
			const int flags = bar->textAlignment | Qt::AlignVCenter | Qt::TextSingleLine;
			p->setPen(qGray(color.rgb()) > 127 ? QColor(0, 0, 0, 160) : QColor(255, 255, 255, 160));
			p->drawText(rect.translated(0, 1), flags, bar->text);
			p->setPen(color);
			p->drawText(rect, flags, bar->text);
			p->restore();
		};
		drawLabel(QRegion(bar->rect).subtracted(fill), bar->palette.color(QPalette::Text));
		drawLabel(fill, Qt::white);
		return;
	}
	if (ce == CE_ProgressBarGroove || ce == CE_ProgressBarContents) {
		if (auto const *o = qstyleoption_cast<QStyleOptionProgressBar const *>(option)) {

			QColor color(0, 128, 255);

			bool horz = o->state & QStyle::State_Horizontal;

			QString key;
			QImage const *image;

			if (horz) {
				key = "horz";
				image = &m->progress_horz;
			} else {
				key = "vert";
				image = &m->progress_vert;
			}

			const QRect area = ce == CE_ProgressBarContents ? progressFillRect(*o) : o->rect;
			if (area.isEmpty()) {
				return;
			}
			p->save();
			if (ce == CE_ProgressBarContents) {
				p->setClipRect(area, Qt::IntersectClip);
				p->fillRect(area, color);
			}
			QPixmap pm;
			const QSize size = area.size();
			key = pixmapKey("progress_bar", key, size, theme(), themeColor());
			if (!QPixmapCache::find(key, &pm)) {
				QImage im = image->scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
				pm = QPixmap::fromImage(im);
				QPixmapCache::insert(key, pm);
			}
			p->setOpacity(0.5);
			p->drawPixmap(option->rect, pm, pm.rect());

			p->restore();
		}
		return;
	}
	if (ce == CE_HeaderSection || ce == CE_HeaderEmptyArea) {
		bool horz = true;
		if (auto const *o = qstyleoption_cast<QStyleOptionHeader const *>(option)) {
			horz = (o->orientation == Qt::Horizontal);
		}
		int x = option->rect.x();
		int y = option->rect.y();
		int w = option->rect.width();
		int h = option->rect.height();
		QColor color_bg = option->palette.color(QPalette::Window);
		auto [lite, dark] = buttonColor(QStyle::State_Raised);
		QLinearGradient gradient;
		gradient.setStart(x, y);
		gradient.setFinalStop(x, y + h / 4.0);
		gradient.setColorAt(0, lite);
		gradient.setColorAt(1, color_bg);
		p->fillRect(x, y, w, h, gradient);
		{ // 仕切り線
			QColor color = option->palette.color(QPalette::Dark);
			p->fillRect(x, y + h - 1, w, 1, color);
			if (horz) {
				p->fillRect(x + w - 1, y, 1, h, color);
			}
		}
		if (ce == CE_HeaderSection) {
			if (horz) {
				p->fillRect(x, y, 1, h, lite);
			}
			if (option->state & QStyle::State_MouseOver) {
				p->save();
				p->fillRect(x, y, w, h, QColor(255, 255, 255, 32));
				p->restore();
			}
		}
		if (option->state & QStyle::State_Sunken) {
			drawFocusFrame(p, option->rect.adjusted(0, 0, -1, -1), 0);
		}
		return;
	}
	if (ce == CE_HeaderLabel) {
		if (auto const *o = qstyleoption_cast<QStyleOptionHeader const *>(option)) {
			QRect rect = o->rect;
			if (rect.isEmpty()) {
				return;
			}
			p->save();
			p->setClipRect(rect, Qt::IntersectClip);
			if (!o->icon.isNull()) {
				int iconExtent = pixelMetric(PM_SmallIconSize, option, widget);
				QPixmap pixmap = o->icon.pixmap(QSize(iconExtent, iconExtent), (o->state & State_Enabled) ? QIcon::Normal : QIcon::Disabled);
				int pixw = int(pixmap.width() / pixmap.devicePixelRatio());

				QRect aligned = alignedRect(o->direction, QFlag(o->iconAlignment), pixmap.size() / pixmap.devicePixelRatio(), rect);
				QRect inter = aligned.intersected(rect);
				p->drawPixmap(inter.x(), inter.y(), pixmap, inter.x() - aligned.x(), inter.y() - aligned.y(), int(aligned.width() * pixmap.devicePixelRatio()), int(pixmap.height() * pixmap.devicePixelRatio()));

				const int margin = pixelMetric(QStyle::PM_HeaderMargin, option, widget);
				if (o->direction == Qt::LeftToRight) {
					rect.setLeft(rect.left() + pixw + margin);
				} else {
					rect.setRight(rect.right() - pixw - margin);
				}
			}
			if (o->state & QStyle::State_On) {
				QFont fnt = p->font();
				fnt.setBold(true);
				p->setFont(fnt);
			}
			int leftmargin = 0;
			auto align = o->textAlignment;
			if (align & Qt::AlignLeft) {
				leftmargin += 4;
			}
			drawItemText(p, rect.adjusted(leftmargin, 0, 0, 0), align, o->palette, (o->state & State_Enabled), o->text, QPalette::ButtonText);
			p->restore();
		}
		return;
	}
#ifdef Q_OS_MAC
	if (ce == CE_DockWidgetTitle) {
		if (auto const *o = qstyleoption_cast<QStyleOptionDockWidget const *>(option)) {
			auto const *dockWidget = qobject_cast<QDockWidget const *>(widget);
			QRect rect = option->rect;
			if (dockWidget && dockWidget->isFloating()) {
				Base::drawControl(ce, option, p, widget);
				return;
			}

			auto const *v2 = qstyleoption_cast<const QStyleOptionDockWidget*>(o);
			bool verticalTitleBar = v2 && v2->verticalTitleBar;

			if (verticalTitleBar) {
				rect.setSize(rect.size().transposed());

				p->translate(rect.left() - 1, rect.top() + rect.width());
				p->rotate(-90);
				p->translate(-rect.left() + 1, -rect.top());
			}

			p->setBrush(option->palette.color(QPalette::Normal, QPalette::Window).darker(110));
			p->setPen(option->palette.color(QPalette::Normal, QPalette::Window).darker(130));
			p->drawRect(rect.adjusted(0, 1, -1, -3));

			int buttonMargin = 4;
			int mw = proxy()->pixelMetric(QStyle::PM_DockWidgetTitleMargin, o, widget);
			int fw = proxy()->pixelMetric(PM_DockWidgetFrameWidth, o, widget);
			auto const *dw = qobject_cast<const QDockWidget *>(widget);
			bool isFloating = dw && dw->isFloating();

			QRect r = option->rect.adjusted(0, 2, -1, -3);
			QRect titleRect = r;

			if (o->closable) {
				QSize sz = proxy()->standardIcon(QStyle::SP_TitleBarCloseButton, o, widget).actualSize(QSize(10, 10));
				titleRect.adjust(0, 0, -sz.width() - mw - buttonMargin, 0);
			}

			if (o->floatable) {
				QSize sz = proxy()->standardIcon(QStyle::SP_TitleBarMaxButton, o, widget).actualSize(QSize(10, 10));
				titleRect.adjust(0, 0, -sz.width() - mw - buttonMargin, 0);
			}

			if (isFloating) {
				titleRect.adjust(0, -fw, 0, 0);
				if (widget && widget->windowIcon().cacheKey() != QApplication::windowIcon().cacheKey()) {
					titleRect.adjust(titleRect.height() + mw, 0, 0, 0);
				}
			} else {
				titleRect.adjust(mw, 0, 0, 0);
				if (!o->floatable && !o->closable) {
					titleRect.adjust(0, 0, -mw, 0);
				}
			}
			if (!verticalTitleBar) {
				titleRect = visualRect(o->direction, r, titleRect);
			}

			if (!o->title.isEmpty()) {
				QString titleText = p->fontMetrics().elidedText(o->title, Qt::ElideRight, verticalTitleBar ? titleRect.height() : titleRect.width());
				const int indent = 4;
				int align = Qt::AlignRight | Qt::AlignVCenter;
				drawItemText(p, rect.adjusted(indent + 1, 1, -indent - 1, -1), align, o->palette, o->state & State_Enabled, titleText, QPalette::WindowText);
			}
		}
		return;
	}
#endif // Q_OS_MAC
#ifdef Q_OS_LINUX
	if (ce == CE_Splitter) {
		p->fillRect(option->rect, option->palette.color(QPalette::Window));
		return;
	}
#endif
	if (ce == CE_ItemViewItem) {
		if (auto const *o = qstyleoption_cast<QStyleOptionViewItem const *>(option)) {
			p->save();
			p->setClipRect(o->rect, Qt::IntersectClip);

			QRect checkRect = subElementRect(SE_ItemViewItemCheckIndicator, o, widget);
			QRect iconRect = subElementRect(SE_ItemViewItemDecoration, o, widget);
			QRect textRect = subElementRect(SE_ItemViewItemText, o, widget);
			textRect.adjust(2, 0, 0, 0);

			// draw the background
			drawPrimitive(PE_PanelItemViewItem, o, p, widget);

			// draw the check mark
			if (o->features & QStyleOptionViewItem::HasCheckIndicator) {
				QStyleOptionViewItem o2(*o);
				o2.rect = checkRect;
				o2.state &= ~(State_HasFocus | State_Off | State_NoChange | State_On);

				switch (o->checkState) {
				case Qt::Unchecked:
					o2.state |= QStyle::State_Off;
					break;
				case Qt::PartiallyChecked:
					o2.state |= QStyle::State_NoChange;
					break;
				case Qt::Checked:
					o2.state |= QStyle::State_On;
					break;
				}
				drawPrimitive(QStyle::PE_IndicatorItemViewItemCheck, &o2, p, widget);
			}

			// draw the icon
			QIcon::Mode mode = QIcon::Normal;
			if (!(o->state & QStyle::State_Enabled)) {
				mode = QIcon::Disabled;
			} else if (o->state & QStyle::State_Selected) {
				mode = QIcon::Selected;
			}
			QIcon::State state = o->state & QStyle::State_Open ? QIcon::On : QIcon::Off;
			o->icon.paint(p, iconRect, o->decorationAlignment, mode, state);

			// draw the text
			if (!o->text.isEmpty()) {
				QPalette::ColorGroup cg = o->state & QStyle::State_Enabled ? QPalette::Normal : QPalette::Disabled;
				if (cg == QPalette::Normal && !(o->state & QStyle::State_Active)) {
					cg = QPalette::Inactive;
				}
				if (o->state & QStyle::State_Selected) {
					p->setPen(o->palette.color(cg, QPalette::HighlightedText));
				} else {
					p->setPen(o->palette.color(cg, QPalette::Text));
				}
				if (o->state & QStyle::State_Editing) { // deprecated
					p->setPen(o->palette.color(cg, QPalette::Text));
					p->drawRect(textRect.adjusted(0, 0, -1, -1));
				}
				drawItemViewText(p, o, textRect);
			}


			p->restore();
		}
		return;
	}
	if (ce == CE_TabBarTab) {
		drawControl(CE_TabBarTabShape, option, p, widget);
		drawControl(CE_TabBarTabLabel, option, p, widget);
		return;
	}
	if (ce == CE_PushButton) {
		drawControl(CE_PushButtonBevel, option, p, widget);
		drawControl(CE_PushButtonLabel, option, p, widget);
		return;
	}
	if (ce == CE_ProgressBar) {
		drawControl(CE_ProgressBarGroove, option, p, widget);
		drawControl(CE_ProgressBarContents, option, p, widget);
		drawControl(CE_ProgressBarLabel, option, p, widget);
		return;
	}
	Base::drawControl(ce, option, p, widget);
}

void DarkStyle::drawComplexControl(ComplexControl cc, const QStyleOptionComplex *option, QPainter *p, const QWidget *widget) const
{
	if (cc == QStyle::CC_ComboBox) {
		if (auto const *o = qstyleoption_cast<QStyleOptionComboBox const *>(option)) {
			SubControls sub = option->subControls;
			if (o->editable) {
#define EP_EDITBORDER_NOSCROLL      6
#define EP_EDITBORDER_HVSCROLL      9
				if (sub & SC_ComboBoxEditField) {
					auto [lite, dark] = buttonColor(option->state);
					QColor darker = option->palette.color(QPalette::Dark);
					p->fillRect(option->rect, darker);
					drawFrame(p, option->rect, dark, lite);
				}
				if (sub & SC_ComboBoxArrow) {
					QRect subRect = subControlRect(CC_ComboBox, option, SC_ComboBoxArrow, widget);
					QStyleOptionComplex opt = *option;
					opt.rect = subRect;
					drawToolButton(p, &opt);
					opt.rect = QRect(subRect.right() - 4, subRect.y() + subRect.height() / 2 - 1, 2, 2);
					drawPrimitive(PE_IndicatorArrowDown, &opt, p, widget);
				}

			} else {
				if (sub & SC_ComboBoxFrame) {
					QStyleOptionButton btn;
					btn.QStyleOption::operator=(*option);
					btn.rect = option->rect.adjusted(-1, -1, 1, 1);
					drawControl(CE_PushButtonBevel, &btn, p, widget);
				}
				if (sub & SC_ComboBoxArrow) {
					QStyleOptionComboBox arrow = *o;
					arrow.rect = subControlRect(CC_ComboBox, o, SC_ComboBoxArrow, widget);
					Base::drawPrimitive(PE_IndicatorArrowDown, &arrow, p, widget);
				}
			}
		}
		return;
	}
	if (cc == QStyle::CC_ToolButton) {
		Base::State flags = option->state;
		if (auto const *o = qstyleoption_cast<QStyleOptionToolButton const *>(option)) {
			QRect button, menuarea;
			button = subControlRect(cc, o, SC_ToolButton, widget);
			menuarea = subControlRect(cc, o, SC_ToolButtonMenu, widget);

			State bflags = o->state & ~State_Sunken;
			State mflags = bflags;
			bool autoRaise = flags & State_AutoRaise;
			if (autoRaise) {
				if (!(bflags & State_MouseOver) || !(bflags & State_Enabled)) {
					bflags &= ~State_Raised;
				}
			}

			if (o->state & State_Sunken) {
				if (o->activeSubControls & SC_ToolButton) {
					bflags |= State_Sunken;
					mflags |= State_MouseOver | State_Sunken;
				} else if (o->activeSubControls & SC_ToolButtonMenu) {
					mflags |= State_Sunken;
					bflags |= State_MouseOver;
				}
			}

			QStyleOption tool(0);
			tool.palette = o->palette;
			if (o->subControls & SC_ToolButton) {
				if (flags & (State_Sunken | State_On | State_Raised) || !autoRaise) {
					tool.rect = option->rect;
					tool.state = bflags;
					drawToolButton(p, &tool);
				}
			}

			if (o->state & State_HasFocus) {
				QStyleOptionFocusRect fr;
				fr.QStyleOption::operator=(*o);
				fr.rect.adjust(3, 3, -3, -3);
				if (o->features & QStyleOptionToolButton::MenuButtonPopup) {
					fr.rect.adjust(0, 0, -pixelMetric(QStyle::PM_MenuButtonIndicator, o, widget), 0);
				}
				drawPrimitive(PE_FrameFocusRect, &fr, p, widget);
			}
			QStyleOptionToolButton label = *o;
			label.state = bflags;
			int fw = 2;
			if (!autoRaise) {
				label.state &= ~State_Sunken;
			}
			label.rect = button.adjusted(fw, fw, -fw, -fw);
			drawControl(CE_ToolButtonLabel, &label, p, widget);

			if (o->subControls & SC_ToolButtonMenu) {
				tool.rect = menuarea;
				tool.state = mflags;
				if (autoRaise) {
					drawPrimitive(PE_IndicatorButtonDropDown, &tool, p, widget);
				} else {
					tool.state = mflags;
					menuarea.adjust(-2, 0, 0, 0);
					// Draw menu button
					if ((bflags & State_Sunken) != (mflags & State_Sunken)){
						p->save();
						p->setClipRect(menuarea);
						tool.rect = option->rect;
						drawToolButton(p, &tool);
						p->restore();
					}
					// Draw arrow
					p->save();
					p->setPen(option->palette.dark().color());
					p->drawLine(menuarea.left(), menuarea.top() + 3, menuarea.left(), menuarea.bottom() - 3);
					p->setPen(option->palette.light().color());
					p->drawLine(menuarea.left() - 1, menuarea.top() + 3, menuarea.left() - 1, menuarea.bottom() - 3);

					tool.rect = menuarea.adjusted(2, 3, -2, -1);
					drawPrimitive(PE_IndicatorArrowDown, &tool, p, widget);
					p->restore();
				}
			} else if (o->features & QStyleOptionToolButton::HasMenu) {
				int mbi = pixelMetric(PM_MenuButtonIndicator, o, widget);
				QRect ir = o->rect;
				QStyleOptionToolButton newBtn = *o;
				newBtn.rect = QRect(ir.right() + 4 - mbi, ir.height() - mbi + 4, mbi - 5, mbi - 5);
				drawPrimitive(PE_IndicatorArrowDown, &newBtn, p, widget);
			}
		}
		return;
	}
	if (cc == QStyle::CC_ScrollBar) {
		bool ishorz = (option->state & State_Horizontal);
		auto *tx = const_cast<ScrollBarTextures *>(ishorz ? &m->hsb : &m->vsb);

		int extent = (ishorz ? tx->slider.im_normal.height() : tx->slider.im_normal.width()) - 2;

		auto DrawNinePatchImage2 = [&](QImage const &image, QRect const &r){
			int w, h;
			if (ishorz) {
				h = extent;
				int d = r.height();
				w = (d == 0) ? 0 : (h * r.width() / d);
			} else {
				w = extent;
				int d = r.width();
				h = (d == 0) ? 0 : (w * r.height() / d);
			}
			drawNinePatchImage(p, image, r, w, h);
		};

		p->fillRect(option->rect, option->palette.color(QPalette::Window));
		p->setRenderHint(QPainter::Antialiasing);

		{
#ifdef Q_OS_MAC
			QRect r = option->rect;
#else
			QRect r1 = subControlRect(CC_ScrollBar, option, SC_ScrollBarAddPage, widget);
			QRect r2 = subControlRect(CC_ScrollBar, option, SC_ScrollBarSubPage, widget);
			QRect r = r1.united(r2);
#endif
			DrawNinePatchImage2(tx->page_bg, r);
		}

#ifndef Q_OS_MAC // macOSのスクロールバーには、ラインステップボタンが無い
		{
			QRect r = subControlRect(CC_ScrollBar, option, SC_ScrollBarSubLine, widget);
			DrawNinePatchImage2(tx->page_bg, r);
		}
		{
			QRect r = subControlRect(CC_ScrollBar, option, SC_ScrollBarAddLine, widget);
			DrawNinePatchImage2(tx->page_bg, r);
		}

		auto DrawAddSubButton = [&](ButtonImages const &ims, SubControl subctl){
			QRect r = subControlRect(CC_ScrollBar, option, subctl, widget);
			QPixmap pm;
			if (!(option->activeSubControls & subctl)) {
				pm = pixmapFromImage(ims.im_normal, r.size());
				p->drawPixmap(r.topLeft(), pm);
			} else {
				pm = pixmapFromImage(ims.im_pressed, r.size());
				p->drawPixmap(r.topLeft(), pm);
			}
		};
		DrawAddSubButton(tx->sub_line, SC_ScrollBarSubLine);
		DrawAddSubButton(tx->add_line, SC_ScrollBarAddLine);
#endif

		{
			QRect r = subControlRect(CC_ScrollBar, option, SC_ScrollBarSlider, widget);
#ifdef Q_OS_MAC // macだとズレて見えるので調整する
			if (ishorz) {
				r = r.translated(1, 0);
			} else {
				r = r.translated(0, 1);
			}
#endif
			if (!(option->activeSubControls & SC_ScrollBarSlider)) {
				DrawNinePatchImage2(tx->slider.im_normal, r);
			} else {
				DrawNinePatchImage2(tx->slider.im_pressed, r);
			}
		}

		return;
	}
	if (cc == CC_GroupBox) {
		if (auto const *o = qstyleoption_cast<QStyleOptionGroupBox const *>(option)) {
			QRect textRect = subControlRect(CC_GroupBox, option, SC_GroupBoxLabel, widget);
			QRect checkBoxRect = subControlRect(CC_GroupBox, option, SC_GroupBoxCheckBox, widget);
			if (o->subControls & QStyle::SC_GroupBoxFrame) {
				QStyleOptionFrame frame;
				frame.QStyleOption::operator=(*o);
				frame.features = o->features;
				frame.lineWidth = o->lineWidth;
				frame.midLineWidth = o->midLineWidth;
				frame.rect = subControlRect(CC_GroupBox, option, SC_GroupBoxFrame, widget);
				p->save();
				QRegion region(o->rect);
				if (!o->text.isEmpty()) {
					bool ltr = o->direction == Qt::LeftToRight;
					QRect finalRect;
					if (o->subControls & QStyle::SC_GroupBoxCheckBox) {
						finalRect = checkBoxRect.united(textRect);
						finalRect.adjust(ltr ? -4 : 0, 0, ltr ? 0 : 4, 0);
					} else {
						finalRect = textRect;
					}
					region -= finalRect;
				}
				p->setClipRegion(region);
				drawPrimitive(PE_FrameGroupBox, &frame, p, widget);
				p->restore();
			}
			// Draw title
			if ((o->subControls & QStyle::SC_GroupBoxLabel) && !o->text.isEmpty()) {
				QColor textColor = o->textColor;
				if (textColor.isValid()) {
					p->setPen(textColor);
				}
				int alignment = int(o->textAlignment);
				if (!styleHint(QStyle::SH_UnderlineShortcut, option, widget)) {
					alignment |= Qt::TextHideMnemonic;
				}

				alignment |= Qt::TextShowMnemonic;
				alignment |= Qt::AlignHCenter;
				drawItemText(p, textRect, alignment, o->palette, o->state & State_Enabled, o->text, QPalette::WindowText);

				if (o->state & State_HasFocus) {
					QStyleOptionFocusRect fropt;
					fropt.QStyleOption::operator=(*o);
					fropt.rect = textRect;
					drawPrimitive(PE_FrameFocusRect, &fropt, p, widget);
				}
			}

			// Draw checkbox
			if (o->subControls & SC_GroupBoxCheckBox) {
				QStyleOptionButton box;
				box.QStyleOption::operator=(*o);
				box.rect = checkBoxRect;
				drawPrimitive(PE_IndicatorCheckBox, &box, p, widget);
			}
		}
		return;
	}
	if (cc == CC_Slider) {
		if (auto const *o = qstyleoption_cast<QStyleOptionSlider const *>(option)) {
			QRect groove = subControlRect(CC_Slider, option, SC_SliderGroove, widget);
			QRect handle = subControlRect(CC_Slider, option, SC_SliderHandle, widget);

			bool horizontal = o->orientation == Qt::Horizontal;
			bool ticksAbove = o->tickPosition & QSlider::TicksAbove;
			bool ticksBelow = o->tickPosition & QSlider::TicksBelow;
			QPixmap cache;
			QBrush oldBrush = p->brush();
			QPen oldPen = p->pen();
			QColor shadowAlpha(Qt::black);
			shadowAlpha.setAlpha(10);

			if ((option->subControls & SC_SliderGroove) && groove.isValid()) {
				QRect rect(0, 0, groove.width(), groove.height());
				QString key = pixmapKey("slider_groove", horizontal ? "horz" : "vert", rect.size(), theme(), themeColor());

				QRectF grooveRect;
				double r = std::min(groove.width(), groove.height()) / 2.0;
				{
					double n = r * 3 / 4;
					grooveRect = QRectF(rect).adjusted(n, n, -n, -n);
					r -= n;
				}

				// draw background groove
				QPixmap cache;
				if (!QPixmapCache::find(key, &cache)) {
					cache = QPixmap(rect.size());
					cache.fill(Qt::transparent);
					QPainter groovePainter(&cache);
					groovePainter.setRenderHint(QPainter::Antialiasing, true);
					groovePainter.translate(0.5, 0.5);
					QLinearGradient gradient;
					if (horizontal) {
						gradient.setStart(grooveRect.center().x(), grooveRect.top());
						gradient.setFinalStop(grooveRect.center().x(), grooveRect.bottom());
					} else {
						gradient.setStart(grooveRect.left(), grooveRect.center().y());
						gradient.setFinalStop(grooveRect.right(), grooveRect.center().y());
					}
					groovePainter.setPen(Qt::NoPen);
					if (theme() == Theme::Dark) {
						gradient.setColorAt(0, themeColor(32));
						gradient.setColorAt(1, themeColor(128));
					// } else if (theme() == Theme::Gray) {
					// 	gradient.setColorAt(0, themeColor(80));
					// 	gradient.setColorAt(1, themeColor(255));
					} else if (theme() == Theme::Light) {
						gradient.setColorAt(0, themeColor(120));
						gradient.setColorAt(1, themeColor(255));
					}
					groovePainter.setBrush(gradient);
					groovePainter.drawRoundedRect(grooveRect, r, r);
					groovePainter.end();
					QPixmapCache::insert(key, cache);
				}
				p->drawPixmap(groove.topLeft(), cache);
			}

			if (option->subControls & SC_SliderTickmarks) {
				int tickSize = pixelMetric(PM_SliderTickmarkOffset, option, widget);
				const int len = pixelMetric(PM_SliderLength, o, widget);
				const int available = std::max(0, (horizontal ? o->rect.width() : o->rect.height()) - len);
				int interval = o->tickInterval;
				if (interval <= 0) {
					interval = o->singleStep;
					if (qint64(interval) * available < 3 * (qint64(o->maximum) - o->minimum)) {
						interval = o->pageStep;
					}
				}
				if (interval <= 0) {
					interval = 1;
				}

				const qint64 end = qint64(o->maximum) + (interval > 1 ? 1 : 0);
				const qint64 count = (end - o->minimum) / interval;
				// 目盛り間隔が 1 px 未満なら、両端を含めて各ピクセルに 1 本ずつ描く。
				const qint64 steps = std::min<qint64>(count, available);
				for (qint64 i = 0; i <= steps; ++i) {
					const qint64 index = steps ? i * count / steps : 0;
					const int v2 = int(std::min<qint64>(o->minimum + index * interval, o->maximum));
					const int pos = sliderPosition(*o, v2, available) + len / 2;
					int extra = 2 - ((v2 == o->minimum || v2 == o->maximum) ? 1 : 0);

					if (horizontal) {
						if (ticksAbove) {
							p->setPen(themeColor(128));
							p->drawLine(pos, o->rect.top() + extra, pos, o->rect.top() + tickSize);
						}
						if (ticksBelow) {
							p->setPen(themeColor(0));
							p->drawLine(pos, o->rect.bottom() - extra, pos, o->rect.bottom() - tickSize);
						}
					} else {
						if (ticksAbove) {
							p->setPen(themeColor(128));
							p->drawLine(o->rect.left() + extra, pos, o->rect.left() + tickSize, pos);
						}
						if (ticksBelow) {
							p->setPen(themeColor(0));
							p->drawLine(o->rect.right() - extra, pos, o->rect.right() - tickSize, pos);
						}
					}
				}
			}
			// draw handle
			if ((option->subControls & SC_SliderHandle) ) {
				QRect handleRect(0, 0, handle.width(), handle.height());
				// QRect r = handleRect.adjusted(1, 1, -1, -1);
				QPainterPath path;
				path.addEllipse(handleRect);
				QString handlePixmapName = pixmapKey(QLatin1String("slider_handle"), "", handle.size(), theme(), themeColor());
				if (!QPixmapCache::find(handlePixmapName, &cache)) {
					cache = QPixmap(handle.size());
					cache.fill(Qt::transparent);
					QPainter handlePainter(&cache);

					handlePainter.setRenderHint(QPainter::Antialiasing, true);
					// handlePainter.translate(0.5, 0.5);
					
					handlePainter.save();
					handlePainter.setClipPath(path);


					auto [handle_light_color, handle_shade_color] = sliderKnobColor();
					
					QLinearGradient gradient;
					gradient.setStart(handleRect.topLeft());
					gradient.setFinalStop(handleRect.bottomRight());
					gradient.setColorAt(0, handle_light_color);
					gradient.setColorAt(1, handle_shade_color);
					handlePainter.fillRect(handleRect, gradient);

					handlePainter.setPen(Qt::white);
					handlePainter.drawArc(handleRect, 50 * 16, 170 * 16);
						
					handlePainter.setPen(Qt::black);
					handlePainter.drawArc(handleRect, 230 * 16, 170 * 16);
					
					QColor highlight_color;
					if (theme() == Theme::Dark) {
						highlight_color = correct_brightness2(themeColor(160).rgb(), 192, 255);
					} else if (theme() == Theme::Light) {
						highlight_color = correct_brightness2(themeColor(255).rgb(), 255, 255);
					}

#if 0
					handlePainter.setPen(QPen(highlight_color, 2));
					handlePainter.setBrush(Qt::NoBrush);
					handlePainter.drawEllipse(r.adjusted(0, 0, 2, 2));
					handlePainter.setPen(QPen(QColor(0, 0, 0), 2));
					handlePainter.setBrush(Qt::NoBrush);
					handlePainter.drawEllipse(r.adjusted(-2, -2, 0, 0));
#endif
					handlePainter.restore();
					handlePainter.end();
					QPixmapCache::insert(handlePixmapName, cache);
				}

				QPoint topleft = handle.topLeft();
				p->drawPixmap(topleft, cache);

				if ((option->state & State_HasFocus) && (option->state & State_KeyboardFocusChange)) {
					p->save();
					p->setClipPath(path.translated(topleft));
					p->fillRect(handle, QColor(255, 255, 255, 32));
					p->restore();
				}
			}
			p->setBrush(oldBrush);
			p->setPen(oldPen);
		}
		return;
	}
	//	qDebug() << cc;
	Base::drawComplexControl(cc, option, p, widget);
}

enum {
	menuItemHMargin      =  3, // menu item hor text margin
	menuArrowHMargin     =  6, // menu arrow horizontal margin
	menuRightBorder      = 15, // right border on menus
	menuCheckMarkWidth   = 12  // checkmarks width on menus
};

QSize DarkStyle::sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size, const QWidget *widget) const
{
	//	return QProxyStyle::sizeFromContents(type, option, size, widget);

	// static const int groupBoxTopMargin       =  3;

	QSize newSize = Base::sizeFromContents(type, option, size, widget);
	switch (type) {
	case CT_PushButton:
		if (const QStyleOptionButton *btn = qstyleoption_cast<const QStyleOptionButton *>(option)) {
			if (!btn->text.isEmpty() && newSize.width() < 80)
				newSize.setWidth(80);
			if (!btn->icon.isNull() && btn->iconSize.height() > 16)
				newSize -= QSize(0, 2);
		}
		break;
#if 0
	case CT_GroupBox:
		if (option) {
			int topMargin = qMax(pixelMetric(PM_ExclusiveIndicatorHeight), option->fontMetrics.height()) + groupBoxTopMargin;
			newSize += QSize(10, topMargin); // Add some space below the groupbox
		}
		break;
	case CT_RadioButton:
	case CT_CheckBox:
		newSize += QSize(0, 1);
		break;
	case CT_ToolButton:
		newSize += QSize(2, 2);
		break;
	case CT_SpinBox:
		newSize += QSize(0, -3);
		break;
	case CT_ComboBox:
		newSize += QSize(2, 4);
		break;
	case CT_LineEdit:
		newSize += QSize(0, 4);
		break;
	case CT_MenuBarItem:
		newSize += QSize(8, 5);
		break;
#endif
	case CT_MenuItem:
		if (const QStyleOptionMenuItem *menuItem = qstyleoption_cast<const QStyleOptionMenuItem *>(option)) {
			int w = newSize.width();
			int maxpmw = menuItem->maxIconWidth;
			const int tabSpacing = 20;
			if (menuItem->text.contains(QLatin1Char('\t')))
				w += tabSpacing;
			else if (menuItem->menuItemType == QStyleOptionMenuItem::SubMenu)
				w += 2 * dpiScaled(menuArrowHMargin, option);
			else if (menuItem->menuItemType == QStyleOptionMenuItem::DefaultItem) {
				QFontMetrics fm(menuItem->font);
				QFont fontBold = menuItem->font;
				fontBold.setBold(true);
				QFontMetrics fmBold(fontBold);
				w += fmBold.horizontalAdvance(menuItem->text) - fm.horizontalAdvance(menuItem->text);
			}
			const qreal dpi = DarkStyleHelper::dpi(option);
			const int checkcol = qMax<int>(maxpmw, dpiScaled(menuCheckMarkWidth, dpi)); // Windows always shows a check column
			w += checkcol;
			w += dpiScaled(int(menuRightBorder) + 10, dpi);
			newSize.setWidth(w);
			if (menuItem->menuItemType == QStyleOptionMenuItem::Separator) {
				if (!menuItem->text.isEmpty()) {
					newSize.setHeight(menuItem->fontMetrics.height());
				}
			}
			else if (!menuItem->icon.isNull()) {
				if (const QComboBox *combo = qobject_cast<const QComboBox*>(widget)) {
					newSize.setHeight(qMax(combo->iconSize().height() + 2, newSize.height()));
				}
			}
			newSize.setWidth(newSize.width() + int(dpiScaled(12, dpi)));
			newSize.setWidth(qMax<int>(newSize.width(), int(dpiScaled(120, dpi))));
		}
		break;
#if 0
	case CT_SizeGrip:
		newSize += QSize(4, 4);
		break;
	case CT_MdiControls:
		newSize -= QSize(1, 0);
		break;
#endif
	}
	return newSize;
}

