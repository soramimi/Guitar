#include <common/htmlencode.h>
#include <gtest/gtest.h>
#include <utility>

TEST(HtmlEncode, RecoversAtTheNextEntity)
{
    const std::pair<std::string_view, std::string_view> cases[] = {
        {"A & B &lt;", "A & B <"},
        {"&incomplete&amp; tail&", "&incomplete& tail&"},
        {"&&lt;", "&<"},
        {"&#1&#65;", "&#1A"},
        {"&amp;lt;", "&lt;"},
        {"&amp;&lt;&gt;&quot;&apos;", "&<>\"'"},
        {"&;&unknown;&#;&#65abc;&#-1;&#256;&#999999999999999999999;&#x41;&#12354;",
         "&;&unknown;&#;&#65abc;&#-1;&#256;&#999999999999999999999;&#x41;&#12354;"},
    };
    for (const auto &[input, expected] : cases) {
        SCOPED_TRACE(input);
        const std::string terminated(input);
        EXPECT_EQ(html_decode(input), expected);
        EXPECT_EQ(html_decode(input.data(), input.data() + input.size()), expected);
        EXPECT_EQ(html_decode(input.data(), input.size()), expected);
        EXPECT_EQ(html_decode(terminated.c_str()), expected);
    }
}

TEST(HtmlEncode, RespectsBoundedBuffersAndEmptyInputs)
{
    const char buffer[] = {'A', '&', 'l', 't', ';', '\0', '&', 'x'};
    const std::string expected("A<\0&x", 5);
    EXPECT_EQ(html_decode(buffer, buffer + sizeof(buffer)), expected);
    EXPECT_EQ(html_decode(buffer, sizeof(buffer)), expected);
    EXPECT_EQ(html_decode(std::string_view(buffer, sizeof(buffer))), expected);
    EXPECT_EQ(html_decode(std::string_view(buffer + 1, 3)), "&lt");
    EXPECT_EQ(html_decode(buffer), "A<");
    EXPECT_TRUE(html_decode(std::string_view{}).empty());
    EXPECT_TRUE(html_decode(nullptr, size_t{0}).empty());
    EXPECT_TRUE(html_decode(nullptr, nullptr).empty());
    EXPECT_TRUE(html_decode("").empty());
    EXPECT_TRUE(html_encode(std::string_view{}).empty());
    EXPECT_TRUE(html_encode(nullptr, size_t{0}).empty());
    EXPECT_TRUE(html_encode(nullptr, nullptr).empty());
    EXPECT_TRUE(html_encode("").empty());
}

TEST(HtmlEncode, RoundTripsAllBytesAndKeepsEncodeOverloadsConsistent)
{
    std::string bytes;
    for (unsigned value = 0; value < 256; ++value) bytes.push_back(static_cast<char>(value));

    for (bool utf8through : {false, true}) {
        const auto encoded = html_encode(std::string_view(bytes), utf8through);
        EXPECT_EQ(html_encode(bytes.data(), bytes.size(), utf8through), encoded);
        EXPECT_EQ(html_encode(bytes.data(), bytes.data() + bytes.size(), utf8through), encoded);
        EXPECT_EQ(html_encode(bytes.c_str() + 1, utf8through),
                  html_encode(std::string_view(bytes).substr(1), utf8through));
        EXPECT_EQ(html_decode(std::string_view(encoded)), bytes);
        EXPECT_EQ(html_decode(encoded.data(), encoded.size()), bytes);
        EXPECT_EQ(html_decode(encoded.c_str()), bytes);
    }

    const std::string with_nul("A\0日本語\x01", sizeof("A\0日本語\x01") - 1);
    EXPECT_EQ(html_decode(std::string_view(html_encode(std::string_view(with_nul), false))), with_nul);
    EXPECT_EQ(html_decode("&#0;"), std::string(1, '\0'));
    EXPECT_EQ(html_decode("&#255;"), std::string(1, static_cast<char>(255)));
}

TEST(HtmlEncode, HandlesLongInputWithoutASemicolon)
{
    const std::string input(1 << 20, '&');
    EXPECT_EQ(html_decode(std::string_view(input)), input);
    EXPECT_EQ(html_decode(input + "&lt;"), input + '<');
}
