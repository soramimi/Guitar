
#ifndef __HTMLENCODE_H
#define __HTMLENCODE_H

#include <string>
#include <string_view>
#include <vector>
#include <cstring>
#include <cstdio>

class HtmlEncode {
public:

	static void vecprint(std::vector<char> *out, char c)
	{
		out->push_back(c);
	}

	static void vecprint(std::vector<char> *out, char const *s)
	{
		out->insert(out->end(), s, s + strlen(s));
	}

	static std::string_view to_string(std::vector<char> const &vec)
	{
		if (!vec.empty()) {
			return {vec.data(), vec.size()};
		}
		return {};
	}

	static void html_encode_(char const *ptr, char const *end, bool utf8through, std::vector<char> *vec)
	{
		while (ptr < end) {
			int c = *ptr & 0xff;
			ptr++;
			switch (c) {
			case '&':
				vecprint(vec, "&amp;");
				break;
			case '<':
				vecprint(vec, "&lt;");
				break;
			case '>':
				vecprint(vec, "&gt;");
				break;
			case '\"':
				vecprint(vec, "&quot;");
				break;
			case '\'':
				vecprint(vec, "&apos;");
				break;
			case '\t':
			case '\n':
				vecprint(vec, c);
				break;
			default:
				if (c < 0x80 ? (c < 0x20 || c == '\'') : !utf8through) {
					char tmp[10];
						sprintf(tmp, "&#%u;", static_cast<unsigned>(c));
					vecprint(vec, tmp);
				} else {
					vecprint(vec, c);
				}
			}
		}
	}

	static void html_decode_(char const *ptr, char const *end, std::vector<char> *vec)
	{
		while (ptr < end) {
			if (*ptr != '&') {
				vecprint(vec, *ptr++);
				continue;
			}

			const auto *start = ptr++;
			while (ptr != end && *ptr != ';' && *ptr != '&') ++ptr;
			if (ptr == end || *ptr == '&') {
				vec->insert(vec->end(), start, ptr);
				continue;
			}

			const std::string_view entity(start + 1, ptr - start - 1);
			++ptr;
			if (entity.starts_with('#')) {
				unsigned value = 0;
				bool valid = entity.size() > 1;
				for (size_t i = 1; valid && i < entity.size(); ++i) {
					if (entity[i] < '0' || entity[i] > '9') {
						valid = false;
						break;
					}
					value = value * 10 + static_cast<unsigned>(entity[i] - '0');
					valid = value <= 255;
				}
				if (valid) vecprint(vec, static_cast<char>(value));
				else vec->insert(vec->end(), start, ptr);
			} else if (entity == "amp") {
				vecprint(vec, '&');
			} else if (entity == "lt") {
				vecprint(vec, '<');
			} else if (entity == "gt") {
				vecprint(vec, '>');
			} else if (entity == "quot") {
				vecprint(vec, '"');
			} else if (entity == "apos") {
				vecprint(vec, '\'');
			} else {
				vec->insert(vec->end(), start, ptr);
			}
		}
	}

	static std::string html_encode(char const *ptr, char const *end, bool utf8through)
	{
		if (ptr == end) return {};
		std::vector<char> vec;
		vec.reserve((end - ptr) * 2);
		html_encode_(ptr, end, utf8through, &vec);
		return (std::string)to_string(vec);
	}

	static std::string html_decode(char const *ptr, char const *end)
	{
		if (ptr == end) return {};
		std::vector<char> vec;
		vec.reserve(end - ptr);
		html_decode_(ptr, end, &vec);
		return (std::string)to_string(vec);
	}

	static std::string html_encode(char const *ptr, size_t len, bool utf8through)
	{
		if (len == 0) return {};
		return html_encode(ptr, ptr + len, utf8through);
	}

	static std::string html_decode(char const *ptr, size_t len)
	{
		if (len == 0) return {};
		return html_decode(ptr, ptr + len);
	}

	static std::string html_encode(char const *ptr, bool utf8through)
	{
		return html_encode(ptr, strlen(ptr), utf8through);
	}

	static std::string html_decode(char const *ptr)
	{
		return html_decode(ptr, strlen(ptr));
	}

	static std::string html_encode(std::string_view const &str, bool utf8through)
	{
		if (str.empty()) return {};
		char const *begin = str.data();
		char const *end = begin + str.size();
		char const *ptr = begin;
		while (ptr < end) {
			int c = (unsigned char)*ptr;
			if ((c < 0x20 && c != '\t' && c != '\n') || (c >= 0x80 && !utf8through) || strchr("&<>\"\'", c)) {
				break;
			}
			ptr++;
		}
		if (ptr == end) {
			return (std::string)str;
		}
		std::vector<char> vec;
		vec.reserve(str.size() * 2);
		vec.insert(vec.end(), begin, ptr);
		html_encode_(ptr, end, utf8through, &vec);
		return (std::string)to_string(vec);
	}

	static std::string html_decode(std::string_view const &str)
	{
		const auto entity = str.find('&');
		if (entity == std::string_view::npos) return std::string(str);
		const auto *begin = str.data();
		const auto *ptr = begin + entity;
		std::vector<char> vec;
		vec.reserve(str.size());
		vec.insert(vec.end(), begin, ptr);
		html_decode_(ptr, begin + str.size(), &vec);
		return (std::string)to_string(vec);
	}

};

static inline std::string html_encode(char const *ptr, char const *end, bool utf8through = true)
{
	return HtmlEncode::html_encode(ptr, end, utf8through);
}

static inline std::string html_decode(char const *ptr, char const *end)
{
	return HtmlEncode::html_decode(ptr, end);
}

static inline std::string html_encode(char const *ptr, size_t len, bool utf8through = true)
{
	return HtmlEncode::html_encode(ptr, len, utf8through);
}

static inline std::string html_decode(char const *ptr, size_t len)
{
	return HtmlEncode::html_decode(ptr, len);
}

static inline std::string html_encode(char const *ptr, bool utf8through = true)
{
	return HtmlEncode::html_encode(ptr, strlen(ptr), utf8through);
}

static inline std::string html_decode(char const *ptr)
{
	return HtmlEncode::html_decode(ptr, strlen(ptr));
}

static inline std::string html_encode(std::string_view const &str, bool utf8through = true)
{
	return HtmlEncode::html_encode(str, utf8through);
}

static inline std::string html_decode(std::string_view const &str)
{
	return HtmlEncode::html_decode(str);
}

#endif
