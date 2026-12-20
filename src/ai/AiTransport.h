#pragma once

namespace GenerativeAI {

constexpr int max_response_bytes = 4 * 1024 * 1024;
constexpr int default_timeout_seconds = 120;
constexpr int max_timeout_seconds = 86400;

constexpr bool valid_timeout_seconds(int seconds)
{
	return seconds >= 1 && seconds <= max_timeout_seconds;
}

enum class TransportError {
	None,
	InvalidUrl,
	InvalidProxy,
	Cancelled,
	Timeout,
	ResponseTooLarge,
	Network,
	NotInitialized,
};

} // namespace GenerativeAI
