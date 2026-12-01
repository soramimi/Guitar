#ifndef TERMINALBENCHMARK_H
#define TERMINALBENCHMARK_H

#include <array>
#include <chrono>

namespace terminal_benchmark {

using Clock = std::chrono::steady_clock;
using Duration = Clock::duration;
enum Stage { Parse, Serialize, DocumentRows, InsertRows, RemoveRows, RowLayout, StageCount };
inline std::array<Duration, StageCount> elapsed {};
inline bool enabled = false;

class Scope {
public:
	explicit Scope(Stage stage) : stage_(stage) {}
	~Scope() { stop(); }

	void stop()
	{
		if (!active_) return;
		elapsed[stage_] += Clock::now() - start_;
		active_ = false;
	}

private:
	Stage stage_;
	bool active_ = enabled;
	Clock::time_point start_ = active_ ? Clock::now() : Clock::time_point {};
};

}

#define TERMINAL_BENCHMARK_START(stage) \
	terminal_benchmark::Scope benchmark##stage(terminal_benchmark::stage)
#define TERMINAL_BENCHMARK_STOP(stage) benchmark##stage.stop()

#endif
