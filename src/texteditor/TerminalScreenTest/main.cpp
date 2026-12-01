#include "../TerminalScreen.h"

#include <gtest/gtest.h>

using texteditor::terminal::TerminalScreen;

namespace {

std::u32string active_text(TerminalScreen const &screen, size_t row)
{
	std::u32string result;
	for (size_t column = 0; column < screen.columns(); column++) {
		auto const &cell = screen.cell(row, column);
		if (cell.continuation) continue;
		result.push_back(cell.character);
		result += cell.combining;
	}
	while (!result.empty() && result.back() == U' ') result.pop_back();
	return result;
}

}

TEST(TerminalScreen, CursorLeftOverwritesExistingText)
{
	TerminalScreen screen(20, 4);
	screen.feed("abc\x1b[2DXY");
	EXPECT_EQ(active_text(screen, 0), U"aXY");
}

TEST(TerminalScreen, MovesAcrossRowsAndColumns)
{
	TerminalScreen screen(20, 4);
	screen.feed("first\r\nsecond\x1b[1A\x1b[6C!");
	EXPECT_EQ(active_text(screen, 0), U"first       !");
	EXPECT_EQ(active_text(screen, 1), U"second");
}

TEST(TerminalScreen, KeepsUtf8AndCsiStateAcrossChunks)
{
	TerminalScreen whole(20, 4);
	TerminalScreen chunks(20, 4);
	std::string const input = "A\xe7\x95\x8c\x1b[2D!";
	whole.feed(input);
	chunks.feed(std::string_view(input).substr(0, 2));
	chunks.feed(std::string_view(input).substr(2, 3));
	chunks.feed(std::string_view(input).substr(5, 2));
	chunks.feed(std::string_view(input).substr(7));
	EXPECT_EQ(chunks.rendered_lines(), whole.rendered_lines());
	EXPECT_EQ(active_text(chunks, 0), U"A!");
}

TEST(TerminalScreen, CursorMovementLeavesBlankCells)
{
	TerminalScreen screen(20, 4);
	screen.feed("\x1b[6GX");
	EXPECT_EQ(active_text(screen, 0), U"     X");
	EXPECT_EQ(screen.cursor_column(), 6u);
}

TEST(TerminalScreen, ClampsLargeMovementToScreenEdges)
{
	TerminalScreen screen(10, 3);
	screen.feed("\x1b[999B\x1b[999CX\x1b[999A\x1b[999D!");
	EXPECT_EQ(screen.cell(2, 9).character, U'X');
	EXPECT_EQ(screen.cell(0, 0).character, U'!');
}

TEST(TerminalScreen, HandlesCarriageReturnBackspaceTabAndLineFeedSeparately)
{
	TerminalScreen screen(20, 4);
	screen.feed("abc\rX\bY\tZ\nQ");
	EXPECT_EQ(active_text(screen, 0), U"Ybc     Z");
	EXPECT_EQ(active_text(screen, 1), U"         Q");
}

TEST(TerminalScreen, MaintainsWideAndCombiningCellInvariants)
{
	EXPECT_EQ(TerminalScreen::cell_width(U'A'), 1);
	EXPECT_EQ(TerminalScreen::cell_width(U'日'), 2);
	EXPECT_EQ(TerminalScreen::cell_width(U'\u0301'), 0);

	TerminalScreen screen(10, 3);
	screen.feed("e\xcc\x81\xe7\x95\x8c");
	EXPECT_EQ(screen.cell(0, 0).character, U'e');
	ASSERT_EQ(screen.cell(0, 0).combining.size(), 1u);
	EXPECT_EQ(screen.cell(0, 0).combining[0], U'\x301');
	EXPECT_EQ(screen.cell(0, 1).character, U'界');
	EXPECT_TRUE(screen.cell(0, 2).continuation);

	screen.feed("\x1b[1DX");
	EXPECT_EQ(screen.cell(0, 1).character, U' ');
	EXPECT_FALSE(screen.cell(0, 1).continuation);
	EXPECT_EQ(screen.cell(0, 2).character, U'X');
	EXPECT_FALSE(screen.cell(0, 2).continuation);
}

TEST(TerminalScreen, AmbiguousSymbolsOccupySingleCells)
{
	for (char32_t c : std::u32string(U"\u2500\u2502\u250c\u253c\u2550\u2551\u2588\u2592\u2192\u25a0\u2605\u00b1\u00e9\u03b1")) {
		EXPECT_EQ(TerminalScreen::cell_width(c), 1) << static_cast<uint32_t>(c);
	}
	EXPECT_EQ(TerminalScreen::cell_width(U'\uff21'), 2);
	EXPECT_EQ(TerminalScreen::cell_width(U'\u754c'), 2);
	EXPECT_EQ(TerminalScreen::cell_width(U'\u0301'), 0);
}

TEST(TerminalScreen, BoxDrawingRowsWrapWithoutColumnDrift)
{
	// Like Edit's full-screen output: rows are padded to the terminal width,
	// with no CR/LF between them. Each vertical bar must occupy just one cell.
	std::string const row = "  \xe2\x94\x82       ";
	std::string const output = row + row + row + "status";
	for (size_t chunk_size : {size_t(1), output.size()}) {
		TerminalScreen screen(10, 4);
		for (size_t offset = 0; offset < output.size(); offset += chunk_size) {
			screen.feed(std::string_view(output).substr(offset, chunk_size));
		}
		for (size_t r = 0; r < 3; r++) {
			EXPECT_EQ(active_text(screen, r), U"  \u2502");
			EXPECT_EQ(screen.cell(r, 2).character, U'\u2502');
			EXPECT_FALSE(screen.cell(r, 3).continuation);
		}
		EXPECT_EQ(active_text(screen, 3), U"status");
		EXPECT_EQ(screen.cursor_row(), 3u);
		EXPECT_EQ(screen.cursor_column(), 6u);
		EXPECT_EQ(screen.scrollback_count(), 0u);
	}
}

TEST(TerminalScreen, AppliesForegroundBackgroundAndExtendedColors)
{
	TerminalScreen screen(20, 4);
	screen.feed("\x1b[31;44mA\x1b[38;5;196;48;2;1;2;3mB\x1b[0mC");
	EXPECT_TRUE(screen.cell(0, 0).style.foreground_specified);
	EXPECT_EQ(screen.cell(0, 0).style.foreground, 0x800000u);
	EXPECT_EQ(screen.cell(0, 0).style.background, 0x000080u);
	EXPECT_EQ(screen.cell(0, 1).style.foreground, 0xff0000u);
	EXPECT_EQ(screen.cell(0, 1).style.background, 0x010203u);
	EXPECT_FALSE(screen.cell(0, 2).style.foreground_specified);
	EXPECT_FALSE(screen.cell(0, 2).style.background_specified);
}

TEST(TerminalScreen, SupportsSavedCursorVisibilityAndAutoWrapModes)
{
	TerminalScreen screen(5, 3);
	screen.feed("A\x1b[s\x1b[3;5HZ\x1b[uB\x1b[?25l\x1b[?7l");
	EXPECT_EQ(active_text(screen, 0), U"AB");
	EXPECT_EQ(screen.cell(2, 4).character, U'Z');
	EXPECT_FALSE(screen.cursor_visible());
	EXPECT_FALSE(screen.auto_wrap());

	screen.feed("\x1b[1;5HXY");
	EXPECT_EQ(screen.cell(0, 4).character, U'Y');
}

TEST(TerminalScreen, ErasesTheScreenForTheShellClearSequence)
{
	TerminalScreen screen(12, 3);
	screen.feed("first\r\nsecond\r\nthird\x1b[H\x1b[2J");

	for (size_t row = 0; row < screen.row_count(); row++) {
		EXPECT_EQ(active_text(screen, row), U"");
	}
	EXPECT_EQ(screen.cursor_row(), 0u);
	EXPECT_EQ(screen.cursor_column(), 0u);
}

TEST(TerminalScreen, ErasesTheRequestedPartOfTheCurrentLine)
{
	TerminalScreen screen(12, 2);
	screen.feed("abcdef\x1b[4G\x1b[K");
	EXPECT_EQ(active_text(screen, 0), U"abc");

	screen.feed("\x1b[2J\x1b[Habcdef\x1b[4G\x1b[1K");
	EXPECT_EQ(active_text(screen, 0), U"    ef");
}

TEST(TerminalScreen, RepliesToStandardDeviceAndCursorQueries)
{
	TerminalScreen screen(12, 4);
	screen.feed("\x1b[3;4H\x1b[5n\x1b[6n\x1b[c\x1b[0c");

	EXPECT_EQ(screen.take_pending_responses(),
		"\x1b[0n\x1b[3;4R\x1b[?1;0c\x1b[?1;0c");
	EXPECT_TRUE(screen.take_pending_responses().empty());
}

TEST(TerminalScreen, RepliesRemainCorrectAcrossCsiChunkBoundaries)
{
	TerminalScreen screen(12, 4);
	screen.feed("\x1b[");
	EXPECT_TRUE(screen.take_pending_responses().empty());
	screen.feed("2;5H\x1b[6");
	EXPECT_TRUE(screen.take_pending_responses().empty());
	screen.feed("n");
	EXPECT_EQ(screen.take_pending_responses(), "\x1b[2;5R");
}

TEST(TerminalScreen, RecordsActiveScreenScrollAndAlternateScreenMode)
{
	TerminalScreen screen(4, 2);
	screen.feed("a\r\nb\r\n");
	EXPECT_TRUE(screen.last_feed_scrolled());
	EXPECT_FALSE(screen.alternate_screen_active());

	screen.feed("\x1b[?1049hA\r\nB\r\n");
	EXPECT_TRUE(screen.last_feed_scrolled());
	EXPECT_TRUE(screen.alternate_screen_active());
	EXPECT_EQ(screen.scrollback_count(), 0u);
	EXPECT_EQ(screen.rendered_lines(), (std::vector<std::string>{"B", ""}));
	EXPECT_EQ(screen.cursor_document_row(), 1u);

	screen.feed("\x1b[?1049l");
	EXPECT_FALSE(screen.last_feed_scrolled());
	EXPECT_FALSE(screen.alternate_screen_active());
	EXPECT_EQ(screen.scrollback_count(), 1u);
	EXPECT_EQ(screen.rendered_lines(), (std::vector<std::string>{"a", "b", ""}));
	EXPECT_EQ(screen.cursor_document_row(), 2u);
}

TEST(TerminalScreen, RestoresTextStyleAfterLeavingAlternateScreen)
{
	TerminalScreen screen(10, 2);
	screen.feed("\x1b[32mM\x1b[?1049h\x1b[31;44mA\x1b[?1049h\x1b[?1049lN");

	EXPECT_FALSE(screen.alternate_screen_active());
	EXPECT_TRUE(screen.current_style().foreground_specified);
	EXPECT_EQ(screen.current_style().foreground, 0x008000u);
	EXPECT_FALSE(screen.current_style().background_specified);
	EXPECT_EQ(active_text(screen, 0), U"MN");
	EXPECT_TRUE(screen.cell(0, 1).style.foreground_specified);
	EXPECT_EQ(screen.cell(0, 1).style.foreground, 0x008000u);
	EXPECT_FALSE(screen.cell(0, 1).style.background_specified);

	TerminalScreen default_style_screen(10, 2);
	default_style_screen.feed("\x1b[?1049h\x1b[35;46mA\x1b[?1049lN");
	EXPECT_FALSE(default_style_screen.current_style().foreground_specified);
	EXPECT_FALSE(default_style_screen.current_style().background_specified);
	EXPECT_EQ(active_text(default_style_screen, 0), U"N");
	EXPECT_FALSE(default_style_screen.cell(0, 0).style.foreground_specified);
	EXPECT_FALSE(default_style_screen.cell(0, 0).style.background_specified);
}

TEST(TerminalScreen, KeepsNormalCellsAndCursorWhileResizingTheAlternateScreen)
{
	TerminalScreen screen(8, 3);
	screen.feed("history\r\n\xe7\x95\x8c" "e\xcc\x81\r\nlast\r\n");
	screen.feed("\x1b[3;8H\x1b[s\x1b[?10");
	EXPECT_FALSE(screen.alternate_screen_active());
	screen.feed("49h\x1b[3J\x1b[2Jx");
	ASSERT_TRUE(screen.alternate_screen_active());
	EXPECT_EQ(screen.rendered_lines(), (std::vector<std::string>{"x", "", ""}));
	screen.resize(7, 2);
	screen.feed("\x1b[?1049l\x1b[6n");

	EXPECT_EQ(screen.rendered_lines(), (std::vector<std::string>{
		"history", "\xe7\x95\x8c" "e\xcc\x81", "last"}));
	EXPECT_TRUE(screen.cell(0, 1).continuation);
	EXPECT_EQ(screen.cell(0, 2).combining, U"\u0301");
	EXPECT_EQ(screen.take_pending_responses(), "\x1b[2;7R");
	screen.feed("\x1b[H\x1b[u\x1b[6n");
	EXPECT_EQ(screen.take_pending_responses(), "\x1b[2;7R");
}

TEST(TerminalScreen, RetainsMode47ContentsAndClearsModes1047And1049)
{
	TerminalScreen screen(10, 2);
	screen.feed("normal\x1b[?47hA\x1b[?47l\x1b[?47h");
	EXPECT_EQ(active_text(screen, 0), U"A");
	screen.feed("\x1b[?1047l\x1b[?1047h");
	EXPECT_EQ(active_text(screen, 0), U"");
	screen.feed("B\x1b[?1047l\x1b[?47hC\x1b[?47l\x1b[?1049h");
	EXPECT_EQ(active_text(screen, 0), U"");
	screen.feed("\x1b[?1049l");
	EXPECT_EQ(active_text(screen, 0), U"normal");
	EXPECT_EQ(screen.cursor_column(), 6u);
}

TEST(TerminalScreen, ScrollsAtBottomAndResizesWithoutReflow)
{
	TerminalScreen screen(6, 2);
	screen.feed("one\r\ntwo\r\nthree");
	EXPECT_EQ(screen.scrollback_count(), 1u);
	EXPECT_EQ(active_text(screen, 0), U"two");
	EXPECT_EQ(active_text(screen, 1), U"three");
	screen.resize(4, 3);
	EXPECT_EQ(screen.columns(), 4u);
	EXPECT_EQ(screen.row_count(), 3u);
	EXPECT_EQ(active_text(screen, 0), U"two");
	EXPECT_EQ(active_text(screen, 1), U"thre");
}

TEST(TerminalScreen, ErasesDisplayAndDiscardsOscSequences)
{
	TerminalScreen screen(20, 3);
	screen.feed("A\x1b[2J\x1b]0;title\aB");
	EXPECT_EQ(active_text(screen, 0), U" B");
}

TEST(TerminalScreen, SerializesOnlyChangedRowsWithLongHistory)
{
	TerminalScreen screen(16, 3);
	std::string input;
	for (int i = 0; i < 5000; ++i) input += "history\r\n";
	screen.feed(input);
	auto const initial = screen.take_changes();
	ASSERT_TRUE(initial.full_refresh);
	ASSERT_EQ(initial.lines.size(), initial.line_count);

	screen.feed("progress");
	auto const progress = screen.take_changes();
	ASSERT_FALSE(progress.full_refresh);
	ASSERT_EQ(progress.lines.size(), 1u);
	EXPECT_EQ(progress.lines.front().row, progress.line_count - 1);
	EXPECT_EQ(progress.lines.front().text, "progress");

	screen.feed("\r\x1b[?25l\x1b[6n");
	auto const cursor = screen.take_changes();
	EXPECT_TRUE(cursor.lines.empty());
	EXPECT_FALSE(cursor.cursor_visible);
	EXPECT_EQ(cursor.cursor_row, cursor.line_count - 1);
	EXPECT_EQ(cursor.cursor_column, 0u);
	EXPECT_EQ(screen.take_pending_responses(), "\x1b[3;1R");

	screen.feed("done\r\n");
	auto const scroll = screen.take_changes();
	ASSERT_FALSE(scroll.full_refresh);
	EXPECT_EQ(scroll.removed_front, 0u);
	EXPECT_EQ(scroll.line_count, initial.line_count + 1);
	ASSERT_EQ(scroll.lines.size(), 2u);
	EXPECT_EQ(scroll.lines.front().row, initial.line_count - 1);
	EXPECT_EQ(scroll.lines.back().row, scroll.line_count - 1);
}

TEST(TerminalScreen, ReportsPrefixDeletionAfterScrollingAndClearingInOneChunk)
{
	TerminalScreen screen(12, 2);
	screen.feed("one\r\ntwo\r\nthree");
	auto const initial = screen.take_changes();
	ASSERT_EQ(initial.line_count, 3u);

	screen.feed("\r\nfour\r\nfive\r\nsix\r\n\x1b[3Jlast");
	auto const cleared = screen.take_changes();
	ASSERT_FALSE(cleared.full_refresh);
	EXPECT_EQ(cleared.removed_front, initial.line_count);
	ASSERT_EQ(cleared.lines.size(), 2u);
	EXPECT_EQ(cleared.lines[0].row, 0u);
	EXPECT_EQ(cleared.lines[0].text, "six");
	EXPECT_EQ(cleared.lines[1].text, "last");

	screen.feed("\x1b[?1049hA\r\nB");
	auto const alternate = screen.take_changes();
	EXPECT_TRUE(alternate.full_refresh);
	EXPECT_TRUE(alternate.alternate_screen);
	screen.feed("\r\nC");
	auto const scrolled = screen.take_changes();
	EXPECT_FALSE(scrolled.full_refresh);
	EXPECT_EQ(scrolled.removed_front, 1u);
	ASSERT_EQ(scrolled.lines.size(), 1u);
	EXPECT_EQ(scrolled.lines.front().row, 1u);
	EXPECT_EQ(scrolled.lines.front().text, "C");
}

TEST(TerminalScreen, BoundedScrollbackEvictsTheOldestRowsWithinOneFeed)
{
	TerminalScreen screen(12, 2);
	screen.set_scrollback_limits(3, SIZE_MAX);
	screen.feed("one\r\ntwo\r\nthree\r\nfour\r\n");
	auto const first = screen.take_changes();
	ASSERT_EQ(first.line_count, 5u);
	screen.feed("five\r\nsix\r\n");
	auto const next = screen.take_changes();
	EXPECT_FALSE(next.full_refresh);
	EXPECT_EQ(next.removed_front, 2u);
	EXPECT_EQ(next.removed_normal_front, 2u);
	EXPECT_EQ(next.line_count, 5u);
	EXPECT_EQ(screen.cursor_document_row(), 4u);
	EXPECT_EQ(screen.rendered_lines(), (std::vector<std::string>{"three", "four", "five", "six", ""}));

	screen.feed("\x1b[3J");
	auto const clear = screen.take_changes();
	EXPECT_EQ(clear.removed_front, 3u);
	EXPECT_EQ(screen.retained_scrollback_bytes(), 0u);
	EXPECT_EQ(screen.rendered_lines(), (std::vector<std::string>{"six", ""}));

	screen.set_scrollback_limits(0, SIZE_MAX);
	screen.feed("new\r\n");
	EXPECT_EQ(screen.scrollback_count(), 0u);
	EXPECT_EQ(screen.retained_scrollback_bytes(), 0u);
	EXPECT_EQ(screen.rendered_lines(), (std::vector<std::string>{"new", ""}));
}

TEST(TerminalScreen, ScrollbackByteBudgetCountsCombiningStorageAndResizingWhileHidden)
{
	TerminalScreen screen(12, 2);
	screen.feed("plain\r\nsimple\r\n");
	size_t const plain = screen.retained_scrollback_bytes();
	std::string combined = "e";
	for (int i = 0; i < 100; ++i) combined += "\xcc\x81";
	screen.feed(combined + "\r\nlast\r\n");
	EXPECT_GT(screen.retained_scrollback_bytes(), plain * 3);
	ASSERT_EQ(screen.scrollback_count(), 3u);
	screen.take_changes();
	screen.set_scrollback_limits(100, plain * 2);
	EXPECT_LE(screen.retained_scrollback_bytes(), plain * 2);
	EXPECT_EQ(screen.scrollback_count(), 0u);
	EXPECT_EQ(screen.take_changes().removed_normal_front, 3u);

	screen.feed("more\r\n");
	ASSERT_EQ(screen.scrollback_count(), 1u);
	screen.feed("\x1b[?1049h");
	screen.take_changes();
	screen.resize(256, 2);
	EXPECT_EQ(screen.retained_scrollback_bytes(), 0u);
	EXPECT_EQ(screen.take_changes().removed_normal_front, 1u);
	screen.leave_alternate_screen();
	EXPECT_EQ(screen.rendered_lines(), (std::vector<std::string>{"more", ""}));
}
