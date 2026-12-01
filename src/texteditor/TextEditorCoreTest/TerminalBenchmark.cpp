#include "TerminalBenchmark.h"
#include "../TerminalScreen.h"
#include "../TextEditorView.h"
#include "../TextEditorApp/src/PtyProcessController.h"

#include <QApplication>
#include <QFile>
#include <QTimer>
#include <algorithm>
#include <cstdio>
#include <iostream>
#include <limits>
#include <numeric>
#include <optional>

namespace {

using namespace terminal_benchmark;

constexpr int columns = 80;
constexpr int rows = 25;

double milliseconds(Duration duration)
{
	return std::chrono::duration<double, std::milli>(duration).count();
}

std::string log_lines(int count, bool styled = false, bool pty = false)
{
	std::string bytes;
	for (int i = 0; i < count; ++i) {
		if (styled) bytes += i % 2 ? "\x1b[32m" : "\x1b[31;44m";
		bytes += "log " + std::to_string(1000000 + i);
		bytes += " abcd efgh ijkl mnop qrst uvwx yzab cdef ghij klmn";
		if (styled) bytes += "\x1b[0m";
		bytes += pty ? "\n" : "\r\n";
	}
	return bytes;
}

void report_rss(int progress)
{
	QFile status("/proc/self/status");
	if (!status.open(QIODevice::ReadOnly)) return;
	for (QByteArray line; !(line = status.readLine()).isEmpty();) {
		if (!line.startsWith("VmRSS:")) continue;
		std::cout << "rows_processed=" << progress << " rss_kib="
			<< line.mid(6).trimmed().split(' ').front().constData() << '\n';
		return;
	}
}

void report(char const *name, std::vector<Duration> samples)
{
	if (samples.empty()) return;
	std::sort(samples.begin(), samples.end());
	std::printf("%s n=%zu p50_ms=%.4f p95_ms=%.4f max_ms=%.4f total_ms=%.4f\n",
		name, samples.size(), milliseconds(samples[(samples.size() - 1) / 2]),
		milliseconds(samples[(samples.size() - 1) * 95 / 100]),
		milliseconds(samples.back()),
		milliseconds(std::accumulate(samples.begin(), samples.end(), Duration {})));
}

class BenchmarkView final : public TextEditorView {
public:
	explicit BenchmarkView(bool unlimited_history) : unlimited_history_(unlimited_history)
	{
		QFont font("DejaVu Sans Mono");
		font.setPixelSize(16);
		setTextFont(font);
		setTheme(TextEditorTheme::Light());
		setTerminalMode(true);
		if (unlimited_history_) {
			auto const unlimited = std::numeric_limits<size_t>::max();
			setTerminalScrollbackLimits(unlimited, unlimited);
		}
		set_auto_layout(true);
		resize(fixed_font().basis_char_width() * columns, line_height_px() * rows);
		layoutEditor();
	}

	void receive(std::string_view bytes, bool from_pty = false)
	{
		auto const before = elapsed;
		auto const start = Clock::now();
		if (from_pty) {
			appendTerminalOutput(bytes);
		} else {
			bool const follow = isViewingBottom();
			appendBulk(bytes);
			if (follow && terminalOutputScrolled() && !terminalAlternateScreenActive()) moveToBottom();
		}
		if (enabled) {
			updates.push_back(Clock::now() - start);
			Duration const parsed = elapsed[Parse] - before[Parse];
			Duration const serialized = elapsed[Serialize] - before[Serialize];
			parse.push_back(parsed);
			serialize.push_back(serialized);
			screen_model.push_back(parsed + serialized);
			document_rows.push_back(elapsed[DocumentRows] - before[DocumentRows]);
		}
	}

	int line_count() const { return visual_nlines(); }
	bool has_expected_rows(int expected) const
	{
		int const cap = rows + texteditor::terminal::TerminalScreen::default_scrollback_lines;
		if (unlimited_history_ || expected <= cap) return line_count() == expected;
		// The 80-column workloads hit the row cap. The model can evict up
		// to 128 extra rows at a time to amortize document prefix removal.
		return line_count() > cap - 128 && line_count() <= cap;
	}
	std::vector<Duration> updates;
	std::vector<Duration> paints;
	std::vector<Duration> parse;
	std::vector<Duration> serialize;
	std::vector<Duration> screen_model;
	std::vector<Duration> document_rows;
	std::optional<Clock::time_point> echo_sent;
	bool exit_after_echo_paint = false;
	bool echo_received = false;

protected:
	void paintEvent(QPaintEvent *event) override
	{
		auto const start = Clock::now();
		TextEditorView::paintEvent(event);
		if (enabled) paints.push_back(Clock::now() - start);
		if (echo_received && echo_sent) {
			std::printf("echo_to_paint_ms=%.4f\n", milliseconds(Clock::now() - *echo_sent));
			echo_sent.reset();
			if (exit_after_echo_paint) QCoreApplication::exit(0);
		}
	}

private:
	bool unlimited_history_;
};

int run_pty(QApplication &app, BenchmarkView &view, QString const &mode, int count)
{
	PtyProcessController controller;
	QObject::connect(&view, &TextEditorView::terminalInputRequested,
		&controller, &PtyProcessController::writeInput);
	QTimer heartbeat;
	heartbeat.setTimerType(Qt::PreciseTimer);
	heartbeat.setInterval(1);
	auto const start = Clock::now();
	auto previous_tick = start;
	std::vector<Duration> gaps;
	QObject::connect(&heartbeat, &QTimer::timeout, &app, [&] {
		auto const now = Clock::now();
		gaps.push_back(now - previous_tick);
		previous_tick = now;
	});
	QByteArray echo_output;
	qsizetype bytes_received = 0;
	bool const echo = mode == "echo";
	int const initial_rows = view.line_count();
	QObject::connect(&controller, &PtyProcessController::outputReady, &view,
		[&](QByteArray const &bytes) {
			bytes_received += bytes.size();
			if (echo) {
				echo_output += bytes;
				if (echo_output.contains("ready") && !view.echo_sent && !view.echo_received) {
					view.echo_sent = Clock::now();
					controller.writeInput("ping\r");
				}
				view.echo_received = echo_output.contains("echo:ping");
			}
			if (mode != "pty-raw") view.receive({bytes.constData(), static_cast<size_t>(bytes.size())}, true);
		});
	QObject::connect(&controller, &PtyProcessController::completed, &app,
		[&](int exit_code, QString const &error) {
			std::printf("pty_bytes=%lld completion_ms=%.4f\n",
				static_cast<long long>(bytes_received), milliseconds(Clock::now() - start));
			qsizetype const expected_bytes = static_cast<qsizetype>(log_lines(1).size()) * count;
			bool const valid = echo ? view.echo_received : bytes_received == expected_bytes
				&& (mode == "pty-raw" || view.has_expected_rows(initial_rows + count));
			if (exit_code != 0 || !error.isEmpty() || !valid) {
				app.exit(2);
			} else if (echo && view.echo_sent) {
				view.exit_after_echo_paint = true;
			} else {
				app.exit(0);
			}
		});
	QTimer::singleShot(60000, &app, [&] { app.exit(3); });
	heartbeat.start();
	QStringList const args = echo ? QStringList{"--echo-child"}
		: QStringList{"--produce", QString::number(count)};
	if (!controller.start(app.applicationFilePath(), args, view.terminalSizeInCells())) return 4;
	int const result = app.exec();
	report("gui_timer_gap", std::move(gaps));
	return result;
}

}

int main(int argc, char **argv)
{
	if (argc == 3 && std::string_view(argv[1]) == "--produce") {
		auto const count = QByteArray(argv[2]).toInt();
		std::string const bytes = log_lines(count, false, true);
		return std::fwrite(bytes.data(), 1, bytes.size(), stdout) != bytes.size();
	}
	if (argc == 2 && std::string_view(argv[1]) == "--echo-child") {
		std::cout << "ready" << std::endl;
		std::string input;
		if (!std::getline(std::cin, input)) return 1;
		std::cout << "echo:" << input << std::endl;
		return 0;
	}

	QApplication app(argc, argv);
	QStringList args = app.arguments();
	bool const unlimited_history = args.removeOne("--unlimited-history");
	bool history_ok = false;
	bool count_ok = false;
	bool batch_ok = true;
	int const history = args.value(2).toInt(&history_ok);
	int const count = args.value(3).toInt(&count_ok);
	int const batch = args.value(4, "1").toInt(&batch_ok);
	bool const repaint = args.value(5) == "repaint";
	QString const mode = args.value(1);
	bool const pty = mode == "pty" || mode == "pty-raw" || mode == "echo";
	if (!history_ok || !count_ok || !batch_ok || history < 0 || count <= 0 || batch <= 0
		|| history > std::numeric_limits<int>::max() - rows - count
		|| (!pty && mode != "line" && mode != "progress" && mode != "ansi" && mode != "tiny" && mode != "clear")
		|| (args.size() > 5 && (!repaint || pty)) || args.size() > 6) {
		std::fputs("Usage: TerminalBenchmark {line|progress|ansi|tiny|clear|pty|pty-raw|echo} "
			"HISTORY COUNT [BATCH] [repaint] [--unlimited-history]\n", stderr);
		return 1;
	}

	BenchmarkView view(unlimited_history);
	view.show();
	app.processEvents();
	if (view.terminalSizeInCells() != QSize(columns, rows)) return 5;
	std::printf("mode=%s qt=%s columns=%d rows=%d history=%d count=%d batch=%d "
		"forced_paint=%d unlimited_history=%d\n",
		qPrintable(mode), qVersion(), columns, rows, history, count, batch, repaint, unlimited_history);
	report_rss(0);
	view.receive(log_lines(history + rows - 1));
	app.processEvents();
	report_rss(history);

	enabled = true;
	auto const start = Clock::now();
	int result = 0;
	if (pty) {
		result = run_pty(app, view, mode, count);
	} else {
		int next_rss_sample = std::max(1, count / 10);
		for (int i = 0; i < count;) {
			int const size = mode == "clear" ? 1 : std::min(batch, count - i);
			if (mode == "tiny") {
				std::string_view const bytes = "\x1b[32m\xe7\x95\x8c" "e\xcc\x81\x1b[0m\r\n";
				for (int line = 0; line < size; ++line) {
					for (char byte : bytes) view.receive({&byte, 1});
				}
			} else if (mode == "progress") {
				std::string bytes;
				for (int line = 0; line < size; ++line) {
					bytes += "\rprogress " + std::to_string(i + line);
				}
				view.receive(bytes);
			} else if (mode == "clear") {
				if (i > 0) {
					enabled = false;
					view.receive(log_lines(history));
					app.processEvents();
					enabled = true;
				}
				view.receive("\x1b[3J");
			} else {
				view.receive(log_lines(size, mode == "ansi"));
			}
			if (repaint) view.repaint();
			else app.processEvents();
			i += size;
			if (i >= next_rss_sample) {
				report_rss(history + i);
				next_rss_sample = i + std::max(1, count / 10);
			}
		}
		int expected_rows = rows;
		if (mode != "clear") expected_rows += history + (mode == "progress" ? 0 : count);
		if (!view.has_expected_rows(expected_rows)) result = 6;
	}
	enabled = false;
	std::printf("wall_ms=%.4f\n", milliseconds(Clock::now() - start));
	report_rss(history + count);
	std::printf("retained_history_rows=%d\n", std::max(0, view.line_count() - rows));
	report("append", std::move(view.updates));
	report("parse", std::move(view.parse));
	report("serialize", std::move(view.serialize));
	report("screen_model", std::move(view.screen_model));
	report("document_rows", std::move(view.document_rows));
	report(repaint ? "forced_paint" : "event_loop_paint", std::move(view.paints));
	std::printf("parse_total_ms=%.4f serialize_total_ms=%.4f document_rows_excluding_layout_ms=%.4f "
		"row_insert_total_ms=%.4f row_remove_total_ms=%.4f row_layout_and_index_ms=%.4f\n",
		milliseconds(elapsed[Parse]), milliseconds(elapsed[Serialize]),
		milliseconds(elapsed[DocumentRows] - elapsed[RowLayout]), milliseconds(elapsed[InsertRows]),
		milliseconds(elapsed[RemoveRows]), milliseconds(elapsed[RowLayout]));
	return result;
}
