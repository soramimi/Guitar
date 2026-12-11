#include <ai/GenerativeAI.h>
#include <iostream>
#include <cstdlib>
using namespace GenerativeAI;
static void check(bool ok, const char *input) {
    if (!ok) { std::cerr << "FAIL: " << input << '\n'; std::exit(1); }
}
int main() {
    Model m;
    struct Endpoint { const char *url, *host; int port; };
    for (const auto &t : {Endpoint{"http://localhost:8080/v1/", "localhost", 8080},
        Endpoint{"https://example.com?x=1", "example.com", 443},
        Endpoint{"http://[::1]:11434/v1", "::1", 11434},
        Endpoint{"http://localhost:65535", "localhost", 65535},
        Endpoint{"http://localhost:8080abc", "", 0},
        Endpoint{"http://localhost:99999999999999999999", "", 0},
        Endpoint{"http://localhost:65536", "", 0},
        Endpoint{"http://localhost:0", "", 0},
        Endpoint{"http://localhost:-1", "", 0},
        Endpoint{"http://localhost:", "", 0},
        Endpoint{"http://::1:8080", "", 0}}) {
        m.set_endpoint_url(t.url);
        check(m.host() == t.host && m.port() == t.port, t.url);
    }
    struct URI { const char *uri, *host; int port; const char *name; };
    for (const auto &t : {URI{"ollama:///gemma4:latest", "localhost", 11434, "gemma4:latest"},
        URI{"lmstudio:///vendor/model", "localhost", 1234, "vendor/model"},
        URI{"llamacpp://localhost:8080/", "localhost", 8080, ""},
        URI{"ollama://[::1]:11435/gemma4:latest", "::1", 11435, "gemma4:latest"},
        URI{"lmstudio://server/vendor/model", "server", 1234, "vendor/model"},
        URI{"llamacpp://localhost", "localhost", 8080, ""},
        URI{"ollama://localhost:8080abc/model", "", 0, "model"},
        URI{"openrouter:vendor/model:free", "", 443, "vendor/model:free"},
        URI{"gpt-test", "", 0, "gpt-test"}}) {
        m.parse_model(t.uri);
        check(m.host() == t.host && m.port() == t.port && m.model_name() == t.name, t.uri);
    }
    Model local(ProviderID::Ollama, "ollama://[::1]:11435/gemma4");
    local.set_endpoint_url({});
    check(local.host() == "::1" && local.port() == 11435, "clear endpoint override");
    check(Model::from_name("merge:vendor/model").provider_id() == ProviderID::Merge, "Merge provider");
    EndPoint endpoint;
    Credential cred;
    endpoint.set_chat_endpoint_url("http://localhost:8080/v1/chat/completions", cred);
    auto rewritten = endpoint.url_chat(local, cred, false, HostPort{"::1", 11435});
    check(rewritten == "http://[::1]:11435/v1/chat/completions", "IPv6 rewrite");
    endpoint.set_chat_endpoint_url("http://localhost:8080/v1?tenant=abc", cred);
    check(endpoint.url_models(cred, "") == "http://localhost:8080/v1/models?tenant=abc", "query preservation");
    std::cout << "PASS\n";
}
