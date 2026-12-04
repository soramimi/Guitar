#ifndef TOI_H
#define TOI_H

#include <string_view>
#include <limits>
#include <type_traits>
#include <cctype>

// yet another atoi function
//
// - 先頭の空白を読み飛ばし、任意の符号（+/-）に続く10進数字を解釈する
// - 範囲外の値は numeric_limits<T>::min() / max() に飽和する
//   （符号なし型に負の値を与えた場合は 0 になる）
// - consumed には読み取った文字数を返す。数字が1つもなければ 0
// - overflowed には範囲外で飽和したかどうかを返す
template <typename T>
T toi(std::string_view const &s, size_t *consumed = nullptr, bool *overflowed = nullptr)
{
	static_assert(std::is_integral_v<T>, "T must be an integral type");

	// n * 10 + d が範囲を超えるかどうかの判定に使う境界値
	constexpr T max_div = std::numeric_limits<T>::max() / 10;
	constexpr int max_mod = int(std::numeric_limits<T>::max() % 10);
	constexpr T min_div = std::numeric_limits<T>::min() / 10;
	constexpr int min_mod = -int(std::numeric_limits<T>::min() % 10);

	size_t i = 0;
	while (i < s.size() && isspace((unsigned char)s[i])) {
		i++;
	}

	bool negative = false;
	if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
		negative = (s[i] == '-');
		i++;
	}

	// 負数は負の方向に累積する。
	// 2の補数では |min| > max なので、正で累積してから符号反転すると min を表現できない。
	T n = 0;
	bool overflow = false;
	size_t const digits_begin = i;
	while (i < s.size() && isdigit((unsigned char)s[i])) {
		int d = s[i] - '0';
		i++;
		if (overflow) continue; // 範囲外になった後も数字は読み進める
		if (negative) {
			if (n < min_div || (n == min_div && d > min_mod)) {
				n = std::numeric_limits<T>::min();
				overflow = true;
			} else {
				n = n * 10 - d;
			}
		} else {
			if (n > max_div || (n == max_div && d > max_mod)) {
				n = std::numeric_limits<T>::max();
				overflow = true;
			} else {
				n = n * 10 + d;
			}
		}
	}

	if (i == digits_begin) { // 数字が無い（空文字列、空白のみ、符号のみなど）
		i = 0;
	}
	if (consumed) {
		*consumed = i;
	}
	if (overflowed) {
		*overflowed = overflow;
	}
	return n;
}

#endif // TOI_H
