#ifndef PTYLOGPROGRESS_H
#define PTYLOGPROGRESS_H

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace texteditor {

// Progress records end at CR or LF. Keep an incomplete record across PTY
// reads, independently of the raw terminal stream and the prompt buffer.
class PtyLogProgress {
public:
	struct Update {
		std::string title;
		float fraction;
	};

	std::optional<Update> feed(std::string_view bytes)
	{
		std::optional<Update> latest;
		while (!bytes.empty()) {
			auto const end = bytes.find_first_of("\r\n");
			auto const part = bytes.substr(0, end);
			if (part.size() > max_line_size - line_.size()) overlong_ = true;
			if (!overlong_) line_.append(part);
			if (end == std::string_view::npos) break;
			if (auto update = finish()) latest = std::move(update);
			bytes.remove_prefix(end + 1);
		}
		return latest;
	}

	std::optional<Update> finish()
	{
		auto update = overlong_ ? std::nullopt : parse(line_);
		line_.clear();
		overlong_ = false;
		return update;
	}

private:
	static constexpr size_t max_line_size = 4096;
	std::string line_;
	bool overlong_ = false;

	static std::optional<Update> parse(std::string_view line)
	{
		auto const fraction_start = line.rfind("% (");
		if (fraction_start == std::string_view::npos) return std::nullopt;
		auto const colon = line.rfind(':', fraction_start);
		if (colon == std::string_view::npos) return std::nullopt;
		auto title = line.substr(0, colon);
		auto const first = title.find_first_not_of(" \t");
		if (first == std::string_view::npos) return std::nullopt;
		title = title.substr(first, title.find_last_not_of(" \t") - first + 1);

		char const *end = line.data() + line.size();
		uint64_t numerator = 0;
		uint64_t denominator = 0;
		auto const num = std::from_chars(line.data() + fraction_start + 3, end, numerator);
		if (num.ec != std::errc() || num.ptr == end || *num.ptr != '/') return std::nullopt;
		auto const den = std::from_chars(num.ptr + 1, end, denominator);
		if (den.ec != std::errc() || den.ptr == end || *den.ptr != ')' || denominator == 0) {
			return std::nullopt;
		}
		return Update {std::string(title), static_cast<float>(numerator) / denominator};
	}
};

}

#endif // PTYLOGPROGRESS_H
