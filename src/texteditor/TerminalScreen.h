#ifndef TERMINALSCREEN_H
#define TERMINALSCREEN_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace texteditor::terminal {

struct TerminalStyle {
	bool foreground_specified = false;
	bool background_specified = false;
	uint32_t foreground = 0;
	uint32_t background = 0;

	bool operator == (TerminalStyle const &other) const
	{
		return foreground_specified == other.foreground_specified
			&& background_specified == other.background_specified
			&& foreground == other.foreground
			&& background == other.background;
	}
	bool operator != (TerminalStyle const &other) const { return !(*this == other); }
};

struct TerminalCell {
	char32_t character = U' ';
	std::u32string combining;
	TerminalStyle style;
	bool continuation = false;

	bool operator == (TerminalCell const &other) const
	{
		return character == other.character && combining == other.combining
			&& style == other.style && continuation == other.continuation;
	}
};

struct TerminalScreenChanges {
	struct Line {
		size_t row;
		std::string text;
	};

	// Rows use document coordinates after removing the prefix. Text excludes
	// the logical line separator. A full refresh supplies every resulting row.
	bool full_refresh = false;
	size_t removed_front = 0;
	size_t removed_normal_front = 0;
	size_t line_count = 0;
	std::vector<Line> lines;
	size_t cursor_row = 0;
	size_t cursor_column = 0;
	bool cursor_visible = true;
	bool alternate_screen = false;
};

class TerminalScreen;

class TerminalParser {
public:
	TerminalParser();
	void reset();
	void feed(TerminalScreen *screen, std::string_view bytes);

private:
	enum class State {
		Ground,
		Escape,
		Csi,
		Osc,
		OscEscape,
	};

	State state_ = State::Ground;
	std::string sequence_;
	uint32_t utf8_value_ = 0;
	uint32_t utf8_minimum_ = 0;
	int utf8_remaining_ = 0;

	void process_byte(TerminalScreen *screen, unsigned char byte);
	void process_ground_byte(TerminalScreen *screen, unsigned char byte);
	void emit_codepoint(TerminalScreen *screen, char32_t codepoint);
};

class TerminalScreen {
public:
	static constexpr size_t default_scrollback_lines = 5000;
	static constexpr size_t default_scrollback_bytes = 32 * 1024 * 1024;

	TerminalScreen(size_t columns = 80, size_t rows = 25);
	// Width used by the terminal cell model. Combining characters occupy no new
	// cell; ambiguous characters occupy one, wide/fullwidth characters two.
	static int cell_width(char32_t codepoint);

	void reset();
	void resize(size_t columns, size_t rows);
	void feed(std::string_view bytes);
	void leave_alternate_screen();
	// A zero limit retains no history. Active screen rows are always retained.
	void set_scrollback_limits(size_t max_lines, size_t max_bytes);

	size_t columns() const;
	size_t row_count() const;
	size_t scrollback_count() const;
	size_t retained_scrollback_bytes() const;
	size_t cursor_row() const;
	size_t cursor_column() const;
	size_t cursor_document_row() const;
	size_t cursor_text_column() const;
	bool cursor_visible() const;
	bool auto_wrap() const;
	bool alternate_screen_active() const;
	// True only when the most recent feed() scrolled the active screen upward.
	bool last_feed_scrolled() const;
	TerminalCell const &cell(size_t row, size_t column) const;
	TerminalStyle const &current_style() const;
	std::vector<std::string> rendered_lines() const;
	TerminalScreenChanges take_changes(bool full_refresh = false);
	// Returns terminal replies generated while parsing output, then clears them.
	// Callers must send these bytes back through the PTY input path; they are
	// protocol data and must never be projected as terminal text.
	std::string take_pending_responses();

private:
	friend class TerminalParser;
	using Cells = std::vector<TerminalCell>;
	struct Row {
		Cells cells;
		bool changed = true;
	};
	struct HistoryRow {
		Cells cells;
		size_t bytes;
	};

	struct ScreenBuffer {
		std::vector<Row> lines;
		size_t cursor_row = 0;
		size_t cursor_column = 0;
		size_t saved_cursor_row = 0;
		size_t saved_cursor_column = 0;
		bool pending_wrap = false;
		bool scrolled = false;
	};

	size_t columns_ = 80;
	size_t rows_ = 25;
	ScreenBuffer active_;
	ScreenBuffer inactive_;
	std::deque<HistoryRow> scrollback_;
	// Changed history rows use absolute positions so evicting the prefix
	// does not require rewriting their positions.
	std::deque<size_t> changed_scrollback_rows_;
	size_t scrollback_origin_ = 0;
	size_t scrollback_bytes_ = 0;
	size_t max_scrollback_lines_ = default_scrollback_lines;
	size_t max_scrollback_bytes_ = default_scrollback_bytes;
	size_t projected_line_count_ = 0;
	size_t removed_front_ = 0;
	size_t removed_normal_front_ = 0;
	bool full_refresh_ = true;
	TerminalStyle style_;
	TerminalStyle style_before_alternate_screen_;
	bool cursor_visible_ = true;
	bool auto_wrap_ = true;
	bool alternate_screen_active_ = false;
	std::string pending_responses_;
	TerminalParser parser_;

	Row blank_row() const;
	void normalize_row(Cells &row) const;
	void resize_buffer(ScreenBuffer &buffer);
	void enter_alternate_screen(bool clear);
	static size_t estimate_history_bytes(Cells const &cells);
	void trim_scrollback(bool leave_headroom);
	void discard_scrollback_front();
	void remove_projected_prefix(size_t count);
	void clear_cell(size_t row, size_t column);
	void put_codepoint(char32_t codepoint);
	void line_feed();
	void carriage_return();
	void backspace();
	void horizontal_tab();
	void dispatch_csi(std::string_view parameters, char command);
	void erase_in_display(int mode);
	void erase_in_line(int mode);
	void queue_response(std::string_view response);
	void update_sgr(std::vector<int> const &parameters);
	void save_cursor();
	void restore_cursor();
	std::string render_row(Cells const &row) const;
};

}

#endif // TERMINALSCREEN_H
