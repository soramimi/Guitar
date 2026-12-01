#include "../AbstractTextEditorApplication.h"
#include "../EscapeSequence.h"
#include "../PtyLogProgress.h"
#include "../TerminalScreen.h"
#include "../TextEditorView.h"
#include "../TextEditorApp/src/PtyProcessController.h"

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QScrollBar>
#include <QThread>
#include <QTimer>
#include <gtest/gtest.h>

#include <random>
#include <tuple>

namespace {

struct LayoutSnapshot {
	std::vector<std::vector<std::string>> fragments;
	std::vector<uint32_t> wrap_counts;
	std::vector<std::tuple<uint64_t, uint32_t>> logical_to_visual;
	std::vector<std::tuple<uint32_t, uint32_t, uint32_t>> visual_to_logical;
	uint64_t total_logical_rows = 0;
	uint64_t total_visual_rows = 0;
	bool map_valid = false;

	bool operator == (LayoutSnapshot const &) const = default;
};

class LayoutTestApplication : public AbstractTextEditorApplication {
public:
	explicit LayoutTestApplication(size_t thread_count)
	{
		initEditor();
		setLayoutThreadCount(thread_count);

		QFont font("DejaVu Sans");
		font.setPixelSize(14);
		set_fixed_font(font);
		set_text_font(font);

		set_client_size(180, 240, false);
		setContentWidth(90);
		setTextEditorEngine(std::make_shared<TextEditorEngine>());
		setWrappingMode(WrappingMode::WordWrap);
	}

	void load(std::vector<Document::Line> const &lines)
	{
		setDocument(&lines);
	}

	std::vector<Character> flattened_visual_characters() const
	{
		std::vector<Character> result;
		for (row_index_t vrow = 0; vrow < visual_nlines(); vrow++) {
			CharBuffer *chars = parse_line(vrow);
			if (!chars) continue;
			result.insert(result.end(), chars->begin(), chars->end());
		}
		return result;
	}

	row_index_t visual_line_count() const
	{
		return visual_nlines();
	}

	std::vector<Character> logical_characters(row_index_t row) const
	{
		CharBuffer chars = parse_logical_line(cx(), row);
		return *chars.vec;
	}

	void feed_terminal(std::string_view bytes)
	{
		appendBulk(bytes);
	}

	void resize_terminal(int columns, int rows)
	{
		setTerminalScreenSize(columns, rows);
	}

	texteditor::RowCol terminal_cursor() const
	{
		return terminalCursorPosition();
	}

	void move_editor_cursor(texteditor::RowCol position)
	{
		setCursorPos(position);
	}

	bool line_index_map_valid() const
	{
		return cx()->line_index_map.validate();
	}

	size_t logical_line_count() const
	{
		return document()->logical_lines.size();
	}

	std::vector<std::string> terminal_lines() const
	{
		std::vector<std::string> result;
		for (auto const &line : document()->logical_lines) result.emplace_back(line.text());
		return result;
	}

	size_t indexed_line_count() const
	{
		return cx()->line_index_map.total_logical_row_count();
	}

	void set_terminal_top_row(int row) { set_scroll_vert_pos_row(row); }
	int terminal_top_row() const { return scroll_vert_pos_row(); }
	using AbstractTextEditorApplication::selection_start;
	using AbstractTextEditorApplication::selection_end;
	using AbstractTextEditorApplication::set_selection_start;
	using AbstractTextEditorApplication::set_selection_end;

	bool visual_fragment_positions_match_text_width() const
	{
		for (row_index_t vrow = 0; vrow < visual_nlines(); vrow++) {
			CharBuffer *chars = parse_line(vrow);
			if (!chars || chars->empty()) continue;
			QString text;
			for (Character const &ch : *chars->vec) {
				text.append(QString::fromUcs4(&ch.unicode, 1));
			}
			if (chars->left_x(0, text_font()) != 0) return false;
			if (chars->right_x(static_cast<int>(chars->size()) - 1, text_font()) != text_font().text_width(text)) return false;
		}
		return true;
	}

	LayoutSnapshot snapshot() const
	{
		LayoutSnapshot result;
		Document const *doc = document();
		LineIndexMap const &map = cx()->line_index_map;
		result.total_logical_rows = map.total_logical_row_count();
		result.total_visual_rows = map.total_visual_row_count();
		result.map_valid = map.validate();

		for (size_t lrow = 0; lrow < doc->logical_lines.size(); lrow++) {
			Document::Line const &line = doc->logical_lines[lrow];
			std::vector<std::string> fragments;
			uint32_t logical_length = 0;
			for (Document::Line const &fragment : line.sp->meta.visual_lines) {
				fragments.emplace_back(fragment.text());
				logical_length += fragment.sp->meta.logical_col_len;
			}
			result.fragments.push_back(std::move(fragments));

			auto value = map.find(static_cast<uint32_t>(lrow));
			result.wrap_counts.push_back(value ? value->value() : 0);
			for (uint32_t lcol = 0; lcol <= logical_length; lcol++) {
				auto pos = map.logical_to_visual(static_cast<uint32_t>(lrow), lcol);
				result.logical_to_visual.emplace_back(pos.vrow, pos.vcol);
			}
		}
		for (uint64_t vrow = 0; vrow < result.total_visual_rows; vrow++) {
			auto pos = map.visual_to_logical(vrow);
			result.visual_to_logical.emplace_back(pos.lrow, pos.lcol, pos.wrap_index);
		}
		return result;
	}

protected:
	texteditor::PositionX currentPixelX() const override
	{
		return {};
	}

	void updateVisibility(update_visibility_option_t const &) override
	{
	}
};

std::vector<Document::Line> layout_test_lines()
{
	std::vector<Document::Line> lines;
	for (int i = 0; i < 256; i++) {
		std::string text;
		switch (i % 5) {
		case 0: text = "alpha beta gamma delta epsilon "; break;
		case 1: text = "initial extraordinarilylongword tail "; break;
		case 2: text = "tab\tseparated\tcolumns "; break;
		case 3: text = "日本語とUnicode😀の折り返し "; break;
		default: text = "CamelCase HTTPServer value "; break;
		}
		text += std::to_string(i);
		if (i % 3 != 0) text.push_back('\n');
		lines.emplace_back(text);
	}
	return lines;
}

class FontInitializationTestApplication : public AbstractTextEditorApplication {
public:
	void set_fonts_before_initialization(QFont const &font)
	{
		set_fixed_font(font);
		set_text_font(font);
	}

	void initialize()
	{
		initEditor();
	}

	int text_tab_stop_distance() const
	{
		return text_font().tab_stop_distance();
	}

	int expected_tab_stop_distance() const
	{
		return fixed_font().basis_char_width() * 4;
	}

protected:
	texteditor::PositionX currentPixelX() const override
	{
		return {};
	}

	void updateVisibility(update_visibility_option_t const &) override
	{
	}
};

class InputTestView : public TextEditorView {
public:
	int terminal_cell_width() const
	{
		return fixed_font().basis_char_width();
	}
	int text_origin_x() const
	{
		return linenum_area_width_px() - scroll_horz_pos_px();
	}

	bool document_empty()
	{
		return document()->logical_lines.empty();
	}

	size_t logical_line_count()
	{
		return document()->logical_lines.size();
	}

	std::string first_line_text()
	{
		if (document()->logical_lines.empty()) return {};
		return std::string(document()->logical_lines.front().text());
	}
};

class RepaintTrackingInputTestView : public InputTestView {
public:
	int paint_count = 0;

protected:
	void paintEvent(QPaintEvent *event) override
	{
		paint_count++;
		TextEditorView::paintEvent(event);
	}
};

}

TEST(TextWidthCache, EvictsLeastRecentlyUsedEntry)
{
	texteditor::Font::TextWidthCache cache;
	for (size_t i = 0; i < cache.max_entries; i++) {
		cache.insert(QString::number(i), static_cast<int>(i));
	}

	int width = -1;
	ASSERT_TRUE(cache.lookup(QString::number(0), &width));
	EXPECT_EQ(width, 0);

	cache.insert("new", 123);
	EXPECT_EQ(cache.size(), cache.max_entries);
	EXPECT_FALSE(cache.lookup(QString::number(1), &width));
	EXPECT_TRUE(cache.lookup(QString::number(0), &width));
	EXPECT_TRUE(cache.lookup("new", &width));
	EXPECT_EQ(width, 123);
}

TEST(TextWidthCache, DoesNotCacheLongKeys)
{
	texteditor::Font::TextWidthCache cache;
	QString text(static_cast<qsizetype>(cache.max_key_length + 1), QChar('x'));
	cache.insert(text, 42);

	int width = -1;
	EXPECT_EQ(cache.size(), 0u);
	EXPECT_FALSE(cache.lookup(text, &width));
}

TEST(Font, TabStopChangeClearsWidthCache)
{
	texteditor::Font font;
	font.text_width_cache_.insert("\t", 80);
	font.set_tab_stop_distance(80);
	EXPECT_EQ(font.text_width_cache_.size(), 1u);

	font.set_tab_stop_distance(40);
	EXPECT_EQ(font.text_width_cache_.size(), 0u);
}

TEST(Font, MyHorizontalAdvanceUsesPixelTabStopsWithoutQTextOption)
{
	texteditor::Font font;
	QFont qfont("DejaVu Sans");
	qfont.setPixelSize(14);
	font.set_font(qfont);
	QFontMetrics const metrics(font.font());

	int const tab_stop = 37;
	QString const text = "AV\tB\tC";
	int expected = metrics.horizontalAdvance("AV");
	expected = (expected / tab_stop + 1) * tab_stop;
	expected += metrics.horizontalAdvance("B");
	expected = (expected / tab_stop + 1) * tab_stop;
	expected += metrics.horizontalAdvance("C");

	EXPECT_EQ(font.myHorizontalAdvance(text, tab_stop), expected);
	font.set_tab_stop_distance(tab_stop);
	EXPECT_EQ(font.text_width(text), expected);

	int const exact_stop = metrics.horizontalAdvance("0");
	EXPECT_EQ(font.myHorizontalAdvance("0\tA", exact_stop),
		exact_stop * 2 + metrics.horizontalAdvance("A"));
	EXPECT_EQ(font.myHorizontalAdvance("AV日本語", tab_stop),
		metrics.horizontalAdvance("AV日本語"));
}

TEST(Font, CanBeConfiguredBeforeEditorInitialization)
{
	FontInitializationTestApplication app;
	QFont font("DejaVu Sans");
	font.setPixelSize(14);

	app.set_fonts_before_initialization(font);
	app.initialize();

	EXPECT_EQ(app.text_tab_stop_distance(), app.expected_tab_stop_distance());
}

TEST(CharBuffer, CalculatesAllXPositionsWithLayout)
{
	texteditor::Font font;
	QFont qfont("DejaVu Sans");
	qfont.setPixelSize(14);
	font.set_font(qfont);
	font.set_tab_stop_distance(font.basis_char_width() * 4);

	std::vector<Character> source{
		Character(U'A'),
		Character(U'V'), // カーニングがある組み合わせ
		Character(U'\t'),
		Character(U'e'),
		Character(U'\u0301'), // 結合文字
		Character(U'\U0001f600'),
	};
	CharBuffer chars(source);

	// 最初の問い合わせで、行全体の座標が埋まる。
	EXPECT_EQ(chars.left_x(0, font), 0);
	for (size_t i = 0; i < chars.size(); i++) {
		EXPECT_GE(chars[i].left_x(), 0);
		EXPECT_GE(chars[i].right_x(), chars[i].left_x());
		if (i + 1 < chars.size()) {
			EXPECT_EQ(chars[i].right_x(), chars[i + 1].left_x());
		}
	}

	QString const text = QString::fromUcs4(U"AV\te\u0301\U0001f600");
	EXPECT_EQ(chars.right_x(static_cast<int>(chars.size()) - 1, font), font.text_width(text));
}

TEST(CharBuffer, TreatsLineTerminatorsAsZeroWidth)
{
	texteditor::Font font;
	QFont qfont("DejaVu Sans");
	qfont.setPixelSize(14);
	font.set_font(qfont);

	CharBuffer chars(std::vector<Character>{Character(U'A'), Character(U'\r'), Character(U'\n')});
	EXPECT_EQ(chars.right_x(0, font), chars.left_x(1, font));
	EXPECT_EQ(chars.left_x(1, font), chars.right_x(1, font));
	EXPECT_EQ(chars.left_x(2, font), chars.right_x(2, font));
}

TEST(CharAttr, DistinguishesDefaultAndExplicitBlack)
{
	CharAttr attr;
	EXPECT_FALSE(attr.has_foreground_color());
	EXPECT_FALSE(attr.has_background_color());

	attr.set_foreground_color(0x000000);
	EXPECT_TRUE(attr.has_foreground_color());
	EXPECT_EQ(attr.color, 0u);
	EXPECT_FALSE(attr.has_background_color());

	attr.set_background_color(0x000000);
	EXPECT_TRUE(attr.has_background_color());
	EXPECT_EQ(attr.background_color, 0u);
	EXPECT_TRUE(attr.has_foreground_color());

	attr.clear_foreground_color();
	EXPECT_FALSE(attr.has_foreground_color());
	EXPECT_EQ(attr.color, 0u);
	EXPECT_TRUE(attr.has_background_color());

	attr.clear_background_color();
	EXPECT_FALSE(attr.has_background_color());
	EXPECT_EQ(attr.background_color, 0u);
}

TEST(EscapeSequence, ResetClearsExplicitColor)
{
	EscapeSequence sequence;
	for (char c : std::string("\x1b[30m")) sequence.update(c);
	EXPECT_TRUE(sequence.has_color());
	EXPECT_EQ(sequence.color(), 0u);

	for (char c : std::string("\x1b[0m")) sequence.update(c);
	EXPECT_FALSE(sequence.has_color());
	EXPECT_FALSE(sequence.has_background_color());
}

TEST(EscapeSequence, SupportsEmptyAndMultipleSgrParameters)
{
	EscapeSequence sequence;
	auto update = [&](std::string const &text){
		bool consumed = false;
		for (char c : text) consumed = sequence.update(c);
		return consumed;
	};

	EXPECT_TRUE(update("\x1b[1;31m"));
	EXPECT_TRUE(sequence.has_color());
	EXPECT_EQ(sequence.color(), 0x800000u);

	EXPECT_TRUE(update("\x1b[m"));
	EXPECT_FALSE(sequence.has_color());

	// 色を変えないSGRも、終端の'm'を本文へ流出させない。
	EXPECT_TRUE(update("\x1b[1m"));
	EXPECT_FALSE(sequence.has_color());

	for (char c : std::string("\x1b[36m")) sequence.update(c);
	EXPECT_TRUE(sequence.has_color());
	EXPECT_EQ(sequence.color(), 0x008080u);
	EXPECT_TRUE(update("\x1b[39m"));
	EXPECT_FALSE(sequence.has_color());

	// neofetchが出力するカーソル表示・折り返し制御も、未対応の表示文字として
	// 終端の'h'や'l'を本文へ流出させず、CSI全体を消費する。
	EXPECT_TRUE(update("\x1b[?25l"));
	EXPECT_TRUE(sequence.empty());
	EXPECT_TRUE(update("\x1b[?7h"));
	EXPECT_TRUE(sequence.empty());
	EXPECT_TRUE(update("\x1b[41C"));
	EXPECT_TRUE(sequence.empty());
}

TEST(EscapeSequence, SupportsBackgroundAndExtendedColors)
{
	EscapeSequence sequence;
	auto update = [&](std::string const &text){
		bool consumed = false;
		for (char c : text) consumed = sequence.update(c);
		return consumed;
	};

	EXPECT_TRUE(update("\x1b[31;44m"));
	EXPECT_TRUE(sequence.has_color());
	EXPECT_EQ(sequence.color(), 0x800000u);
	EXPECT_TRUE(sequence.has_background_color());
	EXPECT_EQ(sequence.background_color(), 0x000080u);

	EXPECT_TRUE(update("\x1b[49m"));
	EXPECT_TRUE(sequence.has_color());
	EXPECT_FALSE(sequence.has_background_color());

	EXPECT_TRUE(update("\x1b[48;5;0m"));
	EXPECT_TRUE(sequence.has_background_color());
	EXPECT_EQ(sequence.background_color(), 0x000000u);
	EXPECT_TRUE(update("\x1b[48;5;196m"));
	EXPECT_EQ(sequence.background_color(), 0xff0000u);
	EXPECT_TRUE(update("\x1b[48;5;232m"));
	EXPECT_EQ(sequence.background_color(), 0x080808u);
	EXPECT_TRUE(update("\x1b[103m"));
	EXPECT_EQ(sequence.background_color(), 0xffff00u);

	EXPECT_TRUE(update("\x1b[48;2;10;20;30m"));
	EXPECT_EQ(sequence.background_color(), 0x0a141eu);
	EXPECT_TRUE(update("\x1b[38;5;46m"));
	EXPECT_EQ(sequence.color(), 0x00ff00u);

	uint32_t const saved_background = sequence.background_color();
	EXPECT_TRUE(update("\x1b[48;5m"));
	EXPECT_EQ(sequence.background_color(), saved_background);
	EXPECT_TRUE(update("\x1b[48;2;1;2m"));
	EXPECT_EQ(sequence.background_color(), saved_background);

	EXPECT_TRUE(update("\x1b[0m"));
	EXPECT_FALSE(sequence.has_color());
	EXPECT_FALSE(sequence.has_background_color());
}

TEST(Utf16Text, MapsCodePointRangesToUtf16Ranges)
{
	std::u32string const text = U"A😀B";
	texteditor::Utf16Text utf16(text);
	EXPECT_EQ(utf16.mid(0, 3), QString::fromUcs4(text.data(), text.size()));
	EXPECT_EQ(utf16.mid(0, 1), QString("A"));
	EXPECT_EQ(utf16.mid(1, 2), QString::fromUcs4(text.data() + 1, 1));
	EXPECT_EQ(utf16.mid(2, 3), QString("B"));
}

TEST(Layout, SingleAndEightThreadsProduceIdenticalResults)
{
	std::vector<Document::Line> const lines = layout_test_lines();
	LayoutTestApplication single_thread(1);
	LayoutTestApplication eight_threads(8);

	single_thread.load(lines);
	eight_threads.load(lines);

	EXPECT_EQ(single_thread.layoutThreadCount(), 1u);
	EXPECT_EQ(eight_threads.layoutThreadCount(), 8u);
	LayoutSnapshot const single = single_thread.snapshot();
	LayoutSnapshot const parallel = eight_threads.snapshot();
	EXPECT_TRUE(single.map_valid);
	EXPECT_EQ(single.total_logical_rows, lines.size());
	EXPECT_GT(single.total_visual_rows, single.total_logical_rows);
	EXPECT_TRUE(single == parallel);
}

TEST(PtyLogProgress, ParsesTheLatestCompleteRecordAcrossReads)
{
	texteditor::PtyLogProgress parser;
	EXPECT_FALSE(parser.feed(" Receiving objects: 42% ("));
	auto progress = parser.feed("42/100)\r\nUnpacking: 7% (7/100)\r");
	ASSERT_TRUE(progress);
	EXPECT_EQ(progress->title, "Unpacking");
	EXPECT_FLOAT_EQ(progress->fraction, 0.07f);
	EXPECT_FALSE(parser.feed("Writing: 100% (1/1)"));
	progress = parser.finish();
	ASSERT_TRUE(progress);
	EXPECT_EQ(progress->title, "Writing");
	EXPECT_FLOAT_EQ(progress->fraction, 1.0f);
	EXPECT_FALSE(parser.finish());
}

TEST(PtyLogProgress, IgnoresInvalidAndOverlongRecords)
{
	texteditor::PtyLogProgress parser;
	EXPECT_FALSE(parser.feed("invalid: 50% (1/0)\rnumber: 5% (18446744073709551616/50)\n"));
	EXPECT_FALSE(parser.feed(std::string(5000, 'a') + ": 100% (1/1)\r"));
	auto const progress = parser.feed("recovered: 50% (1/2)\n");
	ASSERT_TRUE(progress);
	EXPECT_EQ(progress->title, "recovered");
	EXPECT_FLOAT_EQ(progress->fraction, 0.5f);
}

TEST(TerminalLayout, ProjectsCursorMovementAndColorsToDocument)
{
	LayoutTestApplication app(1);
	app.setTerminalMode(true);
	app.resize_terminal(20, 4);
	app.feed_terminal("abc\x1b[2D\x1b[31;44mXY\x1b[0m");

	EXPECT_EQ(app.wrappingMode(), AbstractTextEditorApplication::WrappingMode::NoWrap);
	EXPECT_EQ(app.visual_line_count(), 4);
	EXPECT_TRUE(app.line_index_map_valid());
	std::vector<Character> const chars = app.logical_characters(0);
	ASSERT_GE(chars.size(), 3u);
	EXPECT_EQ(chars[0].unicode, U'a');
	EXPECT_EQ(chars[1].unicode, U'X');
	EXPECT_EQ(chars[2].unicode, U'Y');
	for (size_t i = 1; i <= 2; i++) {
		EXPECT_TRUE(chars[i].attr.has_foreground_color());
		EXPECT_EQ(chars[i].attr.color, 0x800000u);
		EXPECT_TRUE(chars[i].attr.has_background_color());
		EXPECT_EQ(chars[i].attr.background_color, 0x000080u);
	}
}

TEST(TerminalLayout, EditorCursorDoesNotChangeTerminalOutputPosition)
{
	LayoutTestApplication app(1);
	app.setTerminalMode(true);
	app.resize_terminal(20, 4);
	app.feed_terminal("abc");
	EXPECT_EQ(app.terminal_cursor().row, 0);
	EXPECT_EQ(app.terminal_cursor().col, 3);

	app.move_editor_cursor({3, 10});
	app.feed_terminal("\x1b[2DX");
	std::vector<Character> const chars = app.logical_characters(0);
	ASSERT_GE(chars.size(), 3u);
	EXPECT_EQ(chars[0].unicode, U'a');
	EXPECT_EQ(chars[1].unicode, U'X');
	EXPECT_EQ(chars[2].unicode, U'c');
	EXPECT_EQ(app.terminal_cursor().row, 0);
	EXPECT_EQ(app.terminal_cursor().col, 2);
	EXPECT_TRUE(app.line_index_map_valid());
}

TEST(TerminalLayout, ProjectsScrollbackWithoutBreakingLineIndexMap)
{
	LayoutTestApplication app(1);
	app.setTerminalMode(true);
	app.resize_terminal(10, 2);
	app.feed_terminal("one\r\ntwo\r\nthree");
	ASSERT_EQ(app.logical_line_count(), 3u);
	EXPECT_TRUE(app.line_index_map_valid());
	auto first = app.logical_characters(0);
	auto second = app.logical_characters(1);
	auto third = app.logical_characters(2);
	ASSERT_GE(first.size(), 3u);
	ASSERT_GE(second.size(), 3u);
	ASSERT_GE(third.size(), 5u);
	EXPECT_EQ(std::u32string({first[0], first[1], first[2]}), U"one");
	EXPECT_EQ(std::u32string({second[0], second[1], second[2]}), U"two");
	EXPECT_EQ(std::u32string({third[0], third[1], third[2], third[3], third[4]}), U"three");
}

TEST(TerminalLayout, DifferentialProjectionMatchesFullProjectionAcrossChunks)
{
	LayoutTestApplication app(1);
	app.setTerminalMode(true);
	texteditor::terminal::TerminalScreen reference(12, 3);
	app.resize_terminal(12, 3);
	auto verify = [&](){
		auto expected = reference.rendered_lines();
		for (size_t i = 0; i + 1 < expected.size(); ++i) expected[i].push_back('\n');
		ASSERT_EQ(app.terminal_lines(), expected);
		EXPECT_EQ(app.indexed_line_count(), expected.size());
		EXPECT_TRUE(app.line_index_map_valid());
		EXPECT_EQ(app.terminal_cursor().row, reference.cursor_document_row());
		EXPECT_EQ(app.terminal_cursor().col, reference.cursor_column());
		EXPECT_EQ(app.isCursorVisible(), reference.cursor_visible());
		EXPECT_EQ(app.terminalAlternateScreenActive(), reference.alternate_screen_active());
	};
	auto feed = [&](std::string_view chunk){
		reference.feed(chunk);
		app.feed_terminal(chunk);
		verify();
	};

	feed("one\r\ntwo\r\n\x1b[31;44m\xe7\x95\x8c" "e\xcc\x81");
	feed("\r\n"); // The previous last row now needs a newline.
	feed("\r\nfour\r\nfive\x1b[3Jlast");
	feed("\x1b[?1049hX\r\nY\r\nZ\r\n\x1b[?25l");
	reference.resize(9, 2);
	app.resize_terminal(9, 2);
	verify();
	reference.leave_alternate_screen();
	app.leaveTerminalAlternateScreen();
	verify();

	std::string const sequences[] = {
		"word\r\n", "\x1b[2J", "\x1b[1K", "\x1b[3J",
		"\x1b[2;2H\xe7\x95\x8c" "e\xcc\x81", "\x1b[32m", "\x1b[m",
		"\x1b[?25h", "\x1b[?25l", "\x1b[?1049h", "\x1b[?1049l",
		"\x1b]0;test\x1b\\", "\x1b[2D", "\n\n\n"
	};
	std::mt19937 random(0x71e2);
	std::string stream;
	for (int i = 0; i < 300; ++i) stream += sequences[random() % std::size(sequences)];
	for (std::string_view rest = stream; !rest.empty();) {
		SCOPED_TRACE(stream.size() - rest.size());
		size_t const size = std::min<size_t>(rest.size(), 1 + random() % 17);
		feed(rest.substr(0, size));
		rest.remove_prefix(size);
	}

	// Replacing the document invalidates a previously consumed delta, even
	// when the new document has the same number of rows.
	std::vector<Document::Line> replacement(app.logical_line_count(), Document::Line(std::string("stale")));
	app.load(replacement);
	feed("\x1b[H");

	app.clear();
	reference.reset();
	feed("fresh");
}

TEST(TerminalLayout, EvictionPreservesViewportSelectionAndIndex)
{
	LayoutTestApplication app(1);
	app.setTerminalMode(true);
	app.set_client_size(180, app.line_height_px() * 2, true);
	app.resize_terminal(16, 2);
	app.setTerminalScrollbackLimits(4, SIZE_MAX);
	app.feed_terminal("one\r\ntwo\r\nthree\r\nfour\r\nfive\r\n");
	app.set_terminal_top_row(1);
	app.set_selection_start({true, 0, 2});
	app.set_selection_end({true, 2, 3});
	app.feed_terminal("six\r\n");

	EXPECT_EQ(app.terminal_top_row(), 0);
	EXPECT_EQ(app.selection_start(), (SelectionAnchor {true, 0, 0}));
	EXPECT_EQ(app.selection_end(), (SelectionAnchor {true, 1, 3}));
	EXPECT_EQ(app.terminal_lines(), (std::vector<std::string>{"two\n", "three\n", "four\n", "five\n", "six\n", ""}));
	EXPECT_EQ(app.indexed_line_count(), 6u);
	EXPECT_TRUE(app.line_index_map_valid());

	app.set_selection_end({true, 0, 3});
	app.set_terminal_top_row(4);
	app.feed_terminal("seven\r\n");
	EXPECT_EQ(app.terminal_top_row(), 4);
	EXPECT_FALSE(app.selection_start());
	EXPECT_FALSE(app.selection_end());
	EXPECT_EQ(app.terminal_lines().front(), "three\n");

	app.set_terminal_top_row(3);
	app.feed_terminal("\x1b[?1049h");
	app.setTerminalScrollbackLimits(2, SIZE_MAX);
	app.feed_terminal("\x1b[?1049l");
	EXPECT_EQ(app.terminal_top_row(), 1);
	EXPECT_EQ(app.terminal_lines(), (std::vector<std::string>{"five\n", "six\n", "seven\n", ""}));
	EXPECT_EQ(app.indexed_line_count(), 4u);
	EXPECT_TRUE(app.line_index_map_valid());
}

#ifndef _WIN32
TEST(PtyProcessController, QueuesLaunchInputAndKeepsChildOutputSeparate)
{
	PtyProcessController controller;
	QByteArray output;
	int exit_code = -1;
	QString error_message;
	bool completed = false;
	QObject::connect(&controller, &PtyProcessController::outputReady,
		[&output](QByteArray const &bytes){ output += bytes; });
	QObject::connect(&controller, &PtyProcessController::completed,
		[&](int code, QString const &error){
			exit_code = code;
			error_message = error;
			completed = true;
		});

	QString const script =
		"stty -echo; IFS= read -r line; printf 'RX=<%s>\\n' $line; stty size";
	ASSERT_TRUE(controller.start("/bin/sh", {"-c", script}, QSize(73, 29)));
	controller.writeInput("launch-input\n");

	QElapsedTimer timer;
	timer.start();
	while (!completed && timer.elapsed() < 5000) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		QThread::msleep(1);
	}

	ASSERT_TRUE(completed);
	EXPECT_EQ(exit_code, 0);
	EXPECT_TRUE(error_message.isEmpty());
	EXPECT_EQ(controller.state(), PtyProcessController::State::Exited);
	EXPECT_NE(output.indexOf("RX=<launch-input>\r\n"), -1);
	EXPECT_NE(output.indexOf("29 73\r\n"), -1);
}

TEST(PtyProcessController, RoutesTerminalRepliesBackToTheSamePty)
{
	InputTestView view;
	view.setTextEditorEngine(std::make_shared<TextEditorEngine>());
	view.setTerminalMode(true);
	view.setTerminalScreenSize(80, 25);

	PtyProcessController controller;
	QByteArray output;
	bool completed = false;
	QObject::connect(&controller, &PtyProcessController::outputReady,
		[&](QByteArray const &bytes){
			output += bytes;
			view.appendBulk(std::string_view(bytes.constData(),
				static_cast<size_t>(bytes.size())));
		});
	QObject::connect(&view, &TextEditorView::terminalInputRequested,
		&controller, &PtyProcessController::writeInput);
	QObject::connect(&controller, &PtyProcessController::completed,
		[&](int exit_code, QString const &error){
			EXPECT_EQ(exit_code, 0);
			EXPECT_TRUE(error.isEmpty());
			completed = true;
		});

	QString const script =
		"stty -icanon min 1 time 0 -echo; printf '\\033[6n\\033[c'; "
		"dd bs=1 count=13 2>/dev/null | od -An -tx1";
	ASSERT_TRUE(controller.start("/bin/sh", {"-c", script}, QSize(80, 25)));

	QElapsedTimer timer;
	timer.start();
	while (!completed && timer.elapsed() < 5000) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		QThread::msleep(1);
	}

	ASSERT_TRUE(completed);
	EXPECT_NE(output.indexOf("1b 5b 31 3b 31 52 1b 5b 3f 31 3b 30 63"), -1)
		<< output.toHex(' ').constData();
}

TEST(PtyProcessController, UnreadInputDoesNotBlockTheGuiEventLoop)
{
	PtyProcessController controller;
	bool completed = false;
	QObject::connect(&controller, &PtyProcessController::completed,
		[&](int, QString const &){ completed = true; });
	ASSERT_TRUE(controller.start("/bin/sh", {"-c", "stty -echo; sleep 30"}, QSize(80, 25)));

	// The child deliberately never reads. The controller must queue this work
	// away from Qt's event loop, then allow an asynchronous stop to complete.
	controller.writeInput(QByteArray(1024 * 1024, 'x'));
	bool timer_fired = false;
	QTimer::singleShot(50, [&timer_fired](){ timer_fired = true; });
	QElapsedTimer timer;
	timer.start();
	while (!timer_fired && timer.elapsed() < 1000) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		QThread::msleep(1);
	}
	EXPECT_TRUE(timer_fired);

	controller.stop();
	timer.restart();
	while (!completed && timer.elapsed() < 5000) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		QThread::msleep(1);
	}
	EXPECT_TRUE(completed);
}

TEST(PtyProcessController, PreservesProgramArgumentBoundaries)
{
	PtyProcessController controller;
	QByteArray output;
	bool completed = false;
	QObject::connect(&controller, &PtyProcessController::outputReady,
		[&output](QByteArray const &bytes){ output += bytes; });
	QObject::connect(&controller, &PtyProcessController::completed,
		[&](int exit_code, QString const &error){
			EXPECT_EQ(exit_code, 0);
			EXPECT_TRUE(error.isEmpty());
			completed = true;
		});

	QString const script = "printf '<%s><%s><%s><%s>' \"$1\" \"$2\" \"$3\" \"$4\"";
	ASSERT_TRUE(controller.start("/bin/sh", {
		"-c", script, "argv0", "", "contains space", "quote\"slash\\日本語"}, QSize(80, 25)));
	QElapsedTimer timer;
	timer.start();
	while (!completed && timer.elapsed() < 5000) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		QThread::msleep(1);
	}

	ASSERT_TRUE(completed);
	EXPECT_EQ(output, QByteArray("<><contains space><quote\"slash\\") + "日本語><>");
}

TEST(PtyProcessController, FlushesBatchedOutputBeforeRestartAndKeepsResizeInSession)
{
	PtyProcessController controller;
	QByteArray output;
	QByteArray restarted_output;
	QByteArray const row = "abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
	QByteArray const expected = (row + "\r\n").repeated(2048) + "old-tail";
	int completed = 0;
	bool delivering = false;
	int chunks = 0;
	bool timer_ran_between_batches = false;
	bool nested_timer_ran = false;
	QObject::connect(&controller, &PtyProcessController::outputReady, &controller,
		[&](QByteArray const &bytes){
			EXPECT_FALSE(delivering);
			EXPECT_LE(bytes.size(), 32 * 1024);
			if (completed) {
				restarted_output += bytes;
				return;
			}
			delivering = true;
			output += bytes;
			if (++chunks == 1) {
				controller.resizeTerminal({90, 30});
				controller.resizeTerminal({91, 31});
				QTimer::singleShot(0, &controller, [&] { nested_timer_ran = true; });
				QCoreApplication::processEvents(QEventLoop::AllEvents);
			} else if (nested_timer_ran) {
				timer_ran_between_batches = true;
			}
			delivering = false;
		});
	QObject::connect(&controller, &PtyProcessController::completed, &controller,
		[&](int code, QString const &error){
			EXPECT_FALSE(delivering);
			EXPECT_EQ(code, 0);
			EXPECT_TRUE(error.isEmpty());
			if (++completed == 1) {
				EXPECT_EQ(output, expected);
				EXPECT_TRUE(controller.start("/bin/sh",
					{"-c", "stty size; printf 'new-tail'"}, {62, 17}));
			}
		});

	QString const script =
		"i=0; while [ \"$i\" -lt 2048 ]; do printf '%s\\n' \"$1\"; i=$((i+1)); done; printf old-tail";
	ASSERT_TRUE(controller.start("/bin/sh", {"-c", script, "child", QString::fromLatin1(row)}, {80, 25}));
	QElapsedTimer timer;
	timer.start();
	while (completed < 2 && timer.elapsed() < 5000) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		QThread::msleep(1);
	}
	EXPECT_EQ(completed, 2);
	EXPECT_TRUE(timer_ran_between_batches);
	EXPECT_EQ(restarted_output, "17 62\r\nnew-tail");
}
#endif

TEST(TextEditorViewInput, TerminalKeysAreRequestedWithoutEditingTheDocument)
{
	InputTestView view;
	view.setTextEditorEngine(std::make_shared<TextEditorEngine>());
	view.setTerminalMode(true);
	size_t const line_count_before = view.logical_line_count();
	QByteArray requested;
	QObject::connect(&view, &TextEditorView::terminalInputRequested,
		[&requested](QByteArray const &bytes){ requested += bytes; });

	QKeyEvent text_event(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, "a");
	QCoreApplication::sendEvent(&view, &text_event);
	QKeyEvent enter_event(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
	QCoreApplication::sendEvent(&view, &enter_event);
	QKeyEvent control_c_event(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
	QCoreApplication::sendEvent(&view, &control_c_event);
	QKeyEvent tab_event(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
	QCoreApplication::sendEvent(&view, &tab_event);
	QKeyEvent backtab_event(QEvent::KeyPress, Qt::Key_Backtab, Qt::ShiftModifier);
	QCoreApplication::sendEvent(&view, &backtab_event);
	QKeyEvent up_event(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
	QCoreApplication::sendEvent(&view, &up_event);
	QKeyEvent down_event(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
	QCoreApplication::sendEvent(&view, &down_event);
	QKeyEvent right_event(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
	QCoreApplication::sendEvent(&view, &right_event);
	QKeyEvent left_event(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier);
	QCoreApplication::sendEvent(&view, &left_event);
	QKeyEvent shortcut_override(QEvent::ShortcutOverride, Qt::Key_C, Qt::ControlModifier);
	shortcut_override.ignore();
	QCoreApplication::sendEvent(&view, &shortcut_override);
	QKeyEvent tab_shortcut_override(QEvent::ShortcutOverride, Qt::Key_Tab, Qt::NoModifier);
	tab_shortcut_override.ignore();
	QCoreApplication::sendEvent(&view, &tab_shortcut_override);

	EXPECT_EQ(requested, "a\r\x03\t\x1b[Z\x1b[A\x1b[B\x1b[C\x1b[D");
	EXPECT_EQ(view.logical_line_count(), line_count_before);
	EXPECT_TRUE(shortcut_override.isAccepted());
	EXPECT_TRUE(tab_shortcut_override.isAccepted());
}

TEST(TextEditorViewInput, TerminalResponsesAreForwardedWithoutBecomingText)
{
	InputTestView view;
	view.setTextEditorEngine(std::make_shared<TextEditorEngine>());
	view.setTerminalMode(true);
	view.setTerminalScreenSize(12, 4);
	QByteArray requested;
	QObject::connect(&view, &TextEditorView::terminalInputRequested,
		[&requested](QByteArray const &bytes){ requested += bytes; });

	view.appendBulk("\x1b[3;4H\x1b[5n\x1b[6n\x1b[c");

	QByteArray const expected("\x1b[0n\x1b[3;4R\x1b[?1;0c");
	EXPECT_EQ(requested, expected);
	EXPECT_EQ(view.first_line_text(), "\n");
}

TEST(TextEditorViewInput, TerminalOutputRequestsImmediateRepaintWithoutScrollingHistory)
{
	RepaintTrackingInputTestView view;
	view.setTextEditorEngine(std::make_shared<TextEditorEngine>());
	view.setTerminalMode(true);
	view.set_client_size(800, 800, true);
	view.setTerminalScreenSize(10, 2);
	view.resize(400, 200);
	view.show();
	QCoreApplication::processEvents();

	for (int i = 0; i < 40; i++) view.appendBulk("x\r\n");
	view.moveToBottom();
	view.scrollUp();
	view.scrollUp();
	int const scroll_top_before = view.scrollTopRow();
	view.paint_count = 0;

	view.appendBulk("updated");
	QCoreApplication::processEvents();

	EXPECT_GT(view.paint_count, 0);
	EXPECT_EQ(view.scrollTopRow(), scroll_top_before);
}

TEST(TextEditorViewInput, LargeTerminalBatchesShareARepaintAndReplyImmediately)
{
	RepaintTrackingInputTestView view;
	view.setTerminalMode(true);
	view.set_client_size(400, 200, true);
	view.setTerminalScreenSize(80, 5);
	view.resize(400, 200);
	view.show();
	QCoreApplication::processEvents();
	view.paint_count = 0;
	QByteArray replies;
	QObject::connect(&view, &TextEditorView::terminalInputRequested, &view,
		[&](QByteArray const &reply){ replies += reply; });

	std::string const batch(16 * 1024, '\r');
	view.appendTerminalOutput(batch + "A\x1b[6n");
	view.appendTerminalOutput(batch + "B\x1b[6n");
	EXPECT_EQ(replies, "\x1b[1;2R\x1b[1;2R");
	EXPECT_EQ(view.first_line_text(), "B\n");
	QCoreApplication::sendPostedEvents(nullptr, QEvent::UpdateRequest);
	EXPECT_EQ(view.paint_count, 0);

	QElapsedTimer timer;
	timer.start();
	while (view.paint_count == 0 && timer.elapsed() < 1000) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		QThread::msleep(1);
	}
	EXPECT_EQ(view.paint_count, 1);
	view.paint_count = 0;
	view.appendTerminalOutput(batch + "C");
	view.appendTerminalOutput("D");
	QCoreApplication::sendPostedEvents(nullptr, QEvent::UpdateRequest);
	EXPECT_EQ(view.first_line_text(), "CD\n");
	EXPECT_EQ(view.paint_count, 1);
}

TEST(TextEditorViewInput, DestroyingTerminalCancelsDelayedViewUpdates)
{
	{
		auto view = std::make_unique<RepaintTrackingInputTestView>();
		view->setTerminalMode(true);
		view->set_client_size(400, 200, true);
		view->setTerminalScreenSize(80, 5);
		view->resize(400, 200);
		view->appendTerminalOutput("terminal text");
		view->show();
		QCoreApplication::processEvents();
		ASSERT_GT(view->paint_count, 0);
		view->appendTerminalOutput(std::string(16 * 1024, '\r') + "pending");
	}
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < 120) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		QThread::msleep(1);
	}
}

TEST(TextEditorViewInput, TerminalMouseHitTestingUsesFixedCells)
{
	InputTestView view;
	view.set_client_size(400, 200, true);
	view.setTextEditorEngine(std::make_shared<TextEditorEngine>());
	view.setTerminalMode(true);
	view.setTerminalScreenSize(10, 2);
	view.appendBulk("A\xe7\x95\x8c" "e\xcc\x81");
	int const cell = view.terminal_cell_width();
	ASSERT_GT(cell, 0);
	ASSERT_EQ(view.first_line_text(), "A\xe7\x95\x8c" "e\xcc\x81\n");
	ASSERT_EQ(view.text_origin_x(), 0);
	ASSERT_NE(view.property_of_visual_line(0), nullptr);
	ASSERT_EQ(view.property_of_visual_line(0)->chars.size(), 5u);

	EXPECT_EQ(view.vpos_from_px(QPoint(cell / 4, 1)).col, 0);
	EXPECT_EQ(view.vpos_from_px(QPoint(cell + cell / 4, 1)).col, 1);
	EXPECT_EQ(view.vpos_from_px(QPoint(2 * cell + 3 * cell / 4, 1)).col, 2);
	EXPECT_EQ(view.vpos_from_px(QPoint(3 * cell + 3 * cell / 4, 1)).col, 4);
}

TEST(TextEditorViewInput, FollowsNormalTerminalScrollbackButNotAlternateScreen)
{
	InputTestView view;
	view.setTextEditorEngine(std::make_shared<TextEditorEngine>());
	view.setTerminalMode(true);
	view.set_client_size(800, 800, true);
	view.setTerminalScreenSize(10, 2);

	auto write_like_main_window = [&view](std::string const &bytes){
		bool const was_viewing_bottom = !view.terminalAlternateScreenActive()
			&& view.isViewingBottom();
		view.appendBulk(bytes);
		if (was_viewing_bottom && view.terminalOutputScrolled()
			&& !view.terminalAlternateScreenActive()) {
			view.moveToBottom();
		}
	};
	auto lines = [](int count){
		std::string result;
		for (int i = 0; i < count; i++) result += "x\r\n";
		return result;
	};

	write_like_main_window(lines(40));
	EXPECT_TRUE(view.isViewingBottom());
	view.scrollUp();
	view.scrollUp();
	EXPECT_FALSE(view.isViewingBottom());
	write_like_main_window(lines(2));
	EXPECT_FALSE(view.isViewingBottom());

	int const history_position = view.scrollTopRow();
	write_like_main_window("\x1b[?1049h" + lines(2));
	EXPECT_TRUE(view.terminalAlternateScreenActive());
	EXPECT_EQ(view.scrollTopRow(), 0);
	EXPECT_EQ(view.logical_line_count(), 2u);
	write_like_main_window("\x1b[?1049l" + lines(2));
	EXPECT_FALSE(view.isViewingBottom());
	EXPECT_EQ(view.scrollTopRow(), history_position);

	view.moveToBottom();
	write_like_main_window("\x1b[?1049h" + lines(2));
	write_like_main_window("\x1b[?1049l" + lines(2));
	EXPECT_TRUE(view.isViewingBottom());
}

TEST(TextEditorViewInput, DisablesVisibleScrollBarsAndRestoresNormalTerminalText)
{
	InputTestView view;
	QScrollBar vertical(Qt::Vertical, &view);
	QScrollBar horizontal(Qt::Horizontal, &view);
	view.bind_scroll_bar(&vertical, &horizontal);
	view.setTerminalMode(true);
	view.setTerminalScreenSize(16, 2);
	view.appendBulk("history\r\nline\r\nprompt> ");
	view.show();
	ASSERT_TRUE(vertical.isEnabled());
	ASSERT_TRUE(horizontal.isEnabled());
	ASSERT_TRUE(vertical.isVisible());
	ASSERT_TRUE(horizontal.isVisible());
	ASSERT_EQ(view.first_line_text(), "history\n");

	view.appendBulk("\x1b[?1049h\x1b[2Jfull screen");
	EXPECT_FALSE(vertical.isEnabled());
	EXPECT_FALSE(horizontal.isEnabled());
	EXPECT_TRUE(vertical.isVisible());
	EXPECT_TRUE(horizontal.isVisible());
	EXPECT_EQ(view.first_line_text(), "full screen\n");
	view.appendBulk("\x1b[?1049l");
	EXPECT_TRUE(vertical.isEnabled());
	EXPECT_TRUE(horizontal.isEnabled());
	EXPECT_EQ(view.logical_line_count(), 3u);
	EXPECT_EQ(view.first_line_text(), "history\n");

	view.setScrollEnabled(false);
	view.appendBulk("\x1b[?1049hfull screen");
	view.leaveTerminalAlternateScreen();
	EXPECT_FALSE(view.terminalAlternateScreenActive());
	EXPECT_FALSE(vertical.isEnabled());
	EXPECT_FALSE(horizontal.isEnabled());
	EXPECT_EQ(view.first_line_text(), "history\n");

	view.setScrollEnabled(true);
	view.appendBulk("\x1b[?1049hfull screen");
	view.clear();
	EXPECT_FALSE(view.terminalAlternateScreenActive());
	EXPECT_TRUE(vertical.isEnabled());
	EXPECT_TRUE(horizontal.isEnabled());
}

TEST(TextEditorViewInput, NormalEditorKeysStillEditTheDocument)
{
	InputTestView view;
	view.setTextEditorEngine(std::make_shared<TextEditorEngine>());
	view.setNormalTextEditorMode(true);
	QKeyEvent text_event(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, "a");
	QCoreApplication::sendEvent(&view, &text_event);
	QKeyEvent tab_event(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
	QCoreApplication::sendEvent(&view, &tab_event);
	QKeyEvent backtab_event(QEvent::KeyPress, Qt::Key_Backtab, Qt::ShiftModifier);
	QCoreApplication::sendEvent(&view, &backtab_event);

	ASSERT_FALSE(view.document_empty());
	EXPECT_EQ(view.first_line_text(), "a\t\t");
}

TEST(TextEditorViewInput, TabDoesNotMoveFocusToAnotherWidget)
{
	QWidget window;
	InputTestView view;
	QWidget focus_target;
	view.setParent(&window);
	focus_target.setParent(&window);
	view.setFocusPolicy(Qt::StrongFocus);
	focus_target.setFocusPolicy(Qt::StrongFocus);
	view.setGeometry(0, 0, 100, 100);
	focus_target.setGeometry(100, 0, 100, 100);
	view.setTextEditorEngine(std::make_shared<TextEditorEngine>());
	view.setNormalTextEditorMode(true);
	window.show();
	view.setFocus();
	QCoreApplication::processEvents();
	ASSERT_TRUE(view.hasFocus());

	QKeyEvent tab_event(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
	QCoreApplication::sendEvent(&view, &tab_event);

	EXPECT_TRUE(view.hasFocus());
	EXPECT_FALSE(focus_target.hasFocus());
	EXPECT_EQ(view.first_line_text(), "\t");
}

int main(int argc, char **argv)
{
	qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
