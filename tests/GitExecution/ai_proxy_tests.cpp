#include <ai/AiApiBridge.h>
#include <ApplicationGlobal.h>
#include <ai/AiHttp.h>
#include <inet/QtProxy.h>
#include <inet/webclient.h>
#include <platform.h>
#include <QTcpServer>
#include <QTcpSocket>
#include <gtest/gtest.h>
#include <array>

namespace {
class AiProxy : public ::testing::Test {
    static constexpr std::array variables{"HTTP_PROXY", "http_proxy", "HTTPS_PROXY", "https_proxy", "NO_PROXY", "no_proxy"};
    std::array<QByteArray, variables.size()> saved;
    QString type;
    QString server;

protected:
    void SetUp() override
    {
        type = global->appsettings.proxy_type;
        server = global->appsettings.proxy_server;
        for (size_t i = 0; i < variables.size(); ++i) {
            saved[i] = qgetenv(variables[i]);
            qunsetenv(variables[i]);
        }
        configure("auto");
    }

    void TearDown() override
    {
        for (size_t i = 0; i < variables.size(); ++i) {
            if (saved[i].isNull()) qunsetenv(variables[i]);
            else qputenv(variables[i], saved[i]);
        }
        configure(type, server);
    }

    static void configure(const QString &type, const QString &server = {})
    {
        global->appsettings.proxy_type = type;
        global->appsettings.proxy_server = server;
        platform::initNetworking();
    }
};

struct HttpProxyStub {
    QByteArray request;
    int connections = 0;
    QTcpServer server;

    bool listen(QHostAddress::SpecialAddress address = QHostAddress::LocalHost)
    {
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            auto *socket = server.nextPendingConnection();
            ++connections;
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, input = QByteArray{}]() mutable {
                input += socket->readAll();
                if (!input.contains("\r\n\r\n")) return;
                request = input;
                QByteArray response;
                if (request.startsWith("CONNECT ")) {
                    response = "502 Bad Gateway";
                } else if (!request.contains("Basic ZHVtbXk6cGFzcw==")) {
                    socket->write("HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"test\"\r\n"
                                  "Content-Length: 0\r\nConnection: close\r\n\r\n");
                    socket->disconnectFromHost();
                    return;
                } else {
                    response = "200 OK";
                }
                const QByteArray body = R"({"data":[{"id":"demo"}]})";
                socket->write("HTTP/1.1 " + response + "\r\nContent-Length: " + QByteArray::number(body.size()) +
                              "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        return server.listen(address);
    }
};
}

TEST(AiProxyParsing, ValidatesPortsAndKeepsProxyDefaults)
{
    const auto http = qt_proxy::parse("127.0.0.1");
    ASSERT_TRUE(http);
    EXPECT_EQ(http->type(), QNetworkProxy::HttpProxy);
    EXPECT_EQ(http->port(), 8080);

    const auto socks = qt_proxy::parse("socks5://dummy:p%40ss@[::1]");
    ASSERT_TRUE(socks);
    EXPECT_EQ(socks->type(), QNetworkProxy::Socks5Proxy);
    EXPECT_EQ(socks->port(), 1080);
    EXPECT_EQ(socks->user().toStdString(), "dummy");
    EXPECT_EQ(socks->password().toStdString(), "p@ss");

    EXPECT_FALSE(qt_proxy::parse("socks5://user@proxy.invalid"));
    EXPECT_FALSE(qt_proxy::parse("socks5://user:" + QString(256, 'x') + "@proxy.invalid"));
    EXPECT_FALSE(qt_proxy::parse("socks5://" + QString(128, QChar(0x00e9)) + ":pass@proxy.invalid"));
    for (const auto *value : {"http://127.0.0.1:", "http://127.0.0.1:/", "http://127.0.0.1:?",
                              "socks5://[::1]:", "http://127.0.0.1:0", "http://127.0.0.1:65536",
                              "http://127.0.0.1:80abc", "https://127.0.0.1:8080"}) {
        SCOPED_TRACE(value);
        EXPECT_FALSE(qt_proxy::parse(value));
    }
}

TEST(AiProxyParsing, MatchesNoProxyAddressesDomainsAndPorts)
{
    const QUrl v6("http://[2001:db8::1]:8080/");
    EXPECT_TRUE(qt_proxy::bypass(v6, "[2001:0db8:0000:0000:0000:0000:0000:0001]:8080"));
    EXPECT_TRUE(qt_proxy::bypass(v6, "2001:db8::/32"));
    EXPECT_FALSE(qt_proxy::bypass(v6, "[2001:db8::1]:8081"));
    EXPECT_FALSE(qt_proxy::bypass(v6, "[2001:db8::1]:"));
    EXPECT_FALSE(qt_proxy::bypass(v6, "[2001:db8::2]"));
    EXPECT_TRUE(qt_proxy::bypass(QUrl("http://[::ffff:192.0.2.1]:8080/"), "[0:0:0:0:0:ffff:c000:201]:8080"));
    EXPECT_TRUE(qt_proxy::bypass(QUrl("http://192.0.2.1/"), "192.0.2.0/24"));
    EXPECT_FALSE(qt_proxy::bypass(QUrl("http://192.0.2.1/"), "192.0.2.2"));
    EXPECT_TRUE(qt_proxy::bypass(QUrl("https://service.example.invalid/"), ".EXAMPLE.INVALID:443"));
    EXPECT_FALSE(qt_proxy::bypass(QUrl("https://similar-example.invalid/"), ".example.invalid"));
    EXPECT_FALSE(qt_proxy::bypass(QUrl("https://service.example.invalid:8443/"), ".example.invalid:443"));
    EXPECT_TRUE(qt_proxy::bypass(QUrl("http://127.0.0.2/"), {}));
    EXPECT_TRUE(qt_proxy::bypass(QUrl("http://[::1]/"), {}));
}

TEST_F(AiProxy, UsesSchemeSpecificEnvironmentAndAppliesManualAndDirectSettings)
{
    qputenv("http_proxy", "127.0.0.1:10001");
    qputenv("HTTP_PROXY", "127.0.0.1:10002");
    qputenv("HTTPS_PROXY", "127.0.0.1:10003");
    qputenv("https_proxy", "127.0.0.1:10004");
    configure("auto");
    EXPECT_EQ(platform::proxyServer(false).toStdString(), "127.0.0.1:10002");
    EXPECT_EQ(platform::proxyServer(true).toStdString(), "127.0.0.1:10003");
    ASSERT_NE(global->webcx()->http_proxy(), nullptr);
    ASSERT_NE(global->webcx()->https_proxy(), nullptr);
    EXPECT_EQ(global->webcx()->http_proxy()->server, "http://127.0.0.1:10002/");
    EXPECT_EQ(global->webcx()->https_proxy()->server, "http://127.0.0.1:10003/");

    qputenv("HTTP_PROXY", "");
    qputenv("HTTPS_PROXY", "");
    configure("auto");
    EXPECT_EQ(platform::proxyServer(false).toStdString(), "127.0.0.1:10001");
    EXPECT_EQ(platform::proxyServer(true).toStdString(), "127.0.0.1:10004");

    qunsetenv("https_proxy");
    configure("auto");
    EXPECT_TRUE(platform::proxyServer(true).isEmpty());
    EXPECT_EQ(global->webcx()->https_proxy(), nullptr);

    configure("manual", "127.0.0.1:10005");
    EXPECT_EQ(platform::proxyServer(false).toStdString(), "127.0.0.1:10005");
    EXPECT_EQ(platform::proxyServer(true).toStdString(), "127.0.0.1:10005");
    configure("none");
    EXPECT_TRUE(platform::proxyServer(false).isEmpty());
    EXPECT_TRUE(platform::proxyServer(true).isEmpty());
}

TEST_F(AiProxy, UsesHttpAuthenticationConnectAndLocalBypass)
{
    for (auto address : {QHostAddress::LocalHost, QHostAddress::LocalHostIPv6}) {
        SCOPED_TRACE(int(address));
        HttpProxyStub proxy;
        ASSERT_TRUE(proxy.listen(address));
        const QString host = address == QHostAddress::LocalHost ? "127.0.0.1" : "[::1]";
        const auto server = "http://dummy:pass@" + host + ':' + QString::number(proxy.server.serverPort());
        qunsetenv("NO_PROXY");
        qputenv("HTTP_PROXY", "http://127.0.0.1:0");
        configure("manual", server);

        AiHttp http({}, 1500);
        EXPECT_EQ(http.get(InetClient::Request("http://0.0.0.0:1/probe")), 200);
        EXPECT_TRUE(proxy.request.startsWith("GET http://0.0.0.0:1/probe HTTP/"));
        EXPECT_TRUE(proxy.request.contains("Basic ZHVtbXk6cGFzcw=="));
        EXPECT_EQ(http.get(InetClient::Request("https://localhost.:8443/probe")), -1);
        EXPECT_TRUE(proxy.request.startsWith("CONNECT localhost.:8443 HTTP/"))
            << proxy.request.left(proxy.request.indexOf("\r\n")).constData();

        const int connections = proxy.connections;
        qputenv("NO_PROXY", "0.0.0.0:1");
        EXPECT_EQ(http.get(InetClient::Request("http://0.0.0.0:1/probe")), -1);
        EXPECT_EQ(http.get(InetClient::Request("http://127.0.0.1:1/probe")), -1);
        EXPECT_EQ(http.get(InetClient::Request("http://[::1]:1/probe")), -1);
        EXPECT_EQ(proxy.connections, connections);
    }
}

TEST_F(AiProxy, SendsHttpThroughSocks5)
{
    QByteArray sent;
    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input = QByteArray{}, stage = 0]() mutable {
            input += socket->readAll();
            if (stage == 0 && input.size() >= 2 && input.size() >= 2 + quint8(input[1])) {
                EXPECT_EQ(input[0], '\x05');
                input.remove(0, 2 + quint8(input[1]));
                socket->write("\x05\x00", 2);
                ++stage;
            }
            if (stage == 1 && input.size() >= 4) {
                // The target is an IPv4 literal. Wait for its address and port.
                if (input.size() < 10) return;
                EXPECT_EQ(input.left(4), QByteArray("\x05\x01\x00\x01", 4));
                input.remove(0, 10);
                socket->write("\x05\x00\x00\x01\x7f\x00\x00\x01\x00\x00", 10);
                ++stage;
            }
            if (stage == 2 && input.contains("\r\n\r\n")) {
                sent = input;
                const QByteArray body = R"({"data":[{"id":"demo"}]})";
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) +
                              "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            }
        });
    });
    qputenv("HTTP_PROXY", "socks5://127.0.0.1:" + QByteArray::number(server.serverPort()));
    AiHttp http({}, 1500);
    EXPECT_EQ(http.get(InetClient::Request("http://0.0.0.0:1/probe")), 200);
    EXPECT_TRUE(sent.startsWith("GET /probe HTTP/"));
    sent.clear();
    GenerativeAI::Model model(GenerativeAI::ProviderID::Custom, "demo");
    model.set_endpoint_url("http://0.0.0.0:1/v1/chat/completions");
    AiApiBridge bridge(model, {"DUMMY_TOKEN"});
    bridge.set_timeout_seconds(2);
    EXPECT_TRUE(bridge.queryModels());
    EXPECT_TRUE(sent.startsWith("GET /v1/models HTTP/"));
    EXPECT_FALSE(sent.toLower().contains("proxy-authorization"));
}

TEST_F(AiProxy, BridgeUsesSelectedRouteAndDestinationAuthority)
{
    QTcpServer proxy;
    ASSERT_TRUE(proxy.listen(QHostAddress::LocalHost));
    QByteArray input;
    QObject::connect(&proxy, &QTcpServer::newConnection, &proxy, [&] {
        auto *socket = proxy.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
            input += socket->readAll();
            if (!input.contains("\r\n\r\n")) return;
            const QByteArray body = R"({"data":[{"id":"demo"}]})";
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) +
                          "\r\nConnection: close\r\n\r\n" + body);
            socket->disconnectFromHost();
        });
    });
    const auto server = "http://127.0.0.1:" + QString::number(proxy.serverPort());
    qputenv("http_proxy", server.toUtf8());
    for (const auto &host : {QByteArray("mock.invalid"), QByteArray("[2001:db8::1]")}) {
        if (host.startsWith('[')) configure("manual", server);
        const auto authority = host + ":8345";
        input.clear();
        GenerativeAI::Model model(GenerativeAI::ProviderID::Custom, "demo");
        model.set_endpoint_url("http://" + authority.toStdString() + "/v1/chat/completions?tenant=a%2Fb#preview");
        AiApiBridge bridge(model, {"DUMMY_TOKEN"});
        bridge.set_timeout_seconds(2);
        ASSERT_TRUE(bridge.queryModels());
        EXPECT_TRUE(input.startsWith("GET http://" + authority + "/v1/models?tenant=a%2Fb HTTP/"));
        EXPECT_TRUE(input.toLower().contains("\r\nhost: " + authority + "\r\n"));
        EXPECT_FALSE(input.contains("#preview"));
    }
}

TEST_F(AiProxy, RejectsInvalidManualProxyUnlessTheTargetIsExcluded)
{
    GenerativeAI::Model model(GenerativeAI::ProviderID::Custom, "demo");
    model.set_endpoint_url("https://mock.invalid/v1/chat/completions");
    AiApiBridge api(model, {"DUMMY_TOKEN"});
    api.set_timeout_seconds(1);
    for (const auto *server : {"", "http://user:DUMMY_PASSWORD@proxy.invalid:0", "http://proxy.invalid/path"}) {
        configure("manual", server);
        auto result = api.request("hello", {});
        EXPECT_EQ(result.d.transport_error, GenerativeAI::TransportError::InvalidProxy);
        EXPECT_EQ(result.error_message().find("DUMMY"), std::string::npos);
    }
    qputenv("no_proxy", "mock.invalid:443");
    const auto route = ai_proxy::resolve(QUrl("https://mock.invalid/"));
    ASSERT_TRUE(route);
    EXPECT_EQ(route->type(), QNetworkProxy::NoProxy);
    EXPECT_FALSE(ai_proxy::resolve(QUrl("https://mock.invalid:8443/")));
}

TEST_F(AiProxy, BridgeAuthenticatesAndReportsProxyFailureWithoutSecrets)
{
    HttpProxyStub proxy;
    ASSERT_TRUE(proxy.listen());
    const auto host = "@127.0.0.1:" + QString::number(proxy.server.serverPort());
    GenerativeAI::Model model(GenerativeAI::ProviderID::Custom, "demo");
    model.set_endpoint_url("http://target.invalid:8345/v1/chat/completions?tenant=DUMMY_QUERY");
    AiApiBridge bridge(model, {"DUMMY_TOKEN"});
    bridge.set_timeout_seconds(2);
    configure("manual", "http://dummy:pass" + host);
    EXPECT_TRUE(bridge.queryModels());
    EXPECT_TRUE(proxy.request.contains("Basic ZHVtbXk6cGFzcw=="));
    configure("manual", "http://dummy:DUMMY_PASSWORD" + host);
    auto result = bridge.request("DUMMY_PROMPT", {});
    EXPECT_EQ(result.d.transport_error, GenerativeAI::TransportError::Network);
    EXPECT_EQ(result.error_message().find("DUMMY"), std::string::npos);
    EXPECT_TRUE(result.d.content.empty());
}
