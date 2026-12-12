#include <QDebug>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUrl>
#include <QUrlQuery>
#include <ai/GenerativeAI.h>
#include <common/fmt.h>
#include <common/joinpath.h>
#include <common/jstream.h>
#include <common/misc.h>
#include <common/toi.h>
#include <charconv>
#include <localvault/src/gui/SecureStoreGUI.h>
#include <localvault/src/vault/SecureBuffer.h>
#include <regex>
#include <set>
#include <sys/stat.h>

namespace GenerativeAI {

/**
 * @brief 既定のAIモデル名を返す。
 * @return デフォルトモデル名の文字列。
 */
std::string Model::default_model()
{
	return "claude-sonnet-5";
}

/**
 * @brief AIプロバイダの完全なマスターテーブルを返す。
 * @return 全プロバイダの情報を保持するベクタへの参照。
 * @note placeholder エントリは API_KEY を管理する都合上設けられた代理アイテムであり、
 *       実際のAPIエンドポイントには対応しない。
 */
const std::vector<ProviderInfo> &complete_provider_table()
{
	static const std::vector<ProviderInfo> provider_info = {
		// id                                      tag                                description                       env_name
		{ProviderID::Invalid,                      "invalid",                         "Invalid",                          ""},
		{ProviderID::Custom,                       "custom",                          "Custom",                           ""},
		// {ProviderID::OpenAI,                       "openai",                          "OpenAI",                           "OPENAI_API_KEY"},
		{ProviderID::OpenAI_responses,             "openai-responses",                "OpenAI / GPT (responses)",         "OPENAI_API_KEY"},
		{ProviderID::OpenAI_chat_completions,      "openai-chat-completions",         "OpenAI / GPT (chat completions)",  "OPENAI_API_KEY"},
		{ProviderID::Anthropic,                    "anthropic",                       "Anthropic / Claude",               "ANTHROPIC_API_KEY"},
		{ProviderID::Google,                       "google",                          "Google / Gemini",                  "GEMINI_API_KEY"},
		{ProviderID::DeepSeek,                     "deepseek",                        "DeepSeek",                         "DEEPSEEK_API_KEY"},
		{ProviderID::MoonshotAI,                   "moonshot",                        "Moonshot AI / Kimi",               "MOONSHOT_API_KEY"},
		{ProviderID::XAI,                          "xai",                             "xAI / Grok",                       "XAI_API_KEY"},
		{ProviderID::PFN,                          "pfn",                             "Preferred Networks / PLaMo",       "PFN_API_KEY"},
		{ProviderID::Sakura,                       "sakura",                          "Sakura AI Engine",                 "SAKURAAI_API_KEY"},
		{ProviderID::Cloudflare,                   "cloudflare",                      "Cloudflare",                       "CLOUDFLARE_API_KEY"},
		{ProviderID::OpenRouter,                   "openrouter",                      "OpenRouter",                       "OPENROUTER_API_KEY"},
		{ProviderID::OrcaRouter,                   "orcarouter",                      "OrcaRouter",                       "ORCAROUTER_API_KEY"},
		{ProviderID::Requesty,                     "requesty",                        "Requesty",                         "REQUESTY_API_KEY"},
		{ProviderID::Merge,                        "merge",                           "Merge Gateway",                    "MERGE_API_KEY"},
		{ProviderID::Kilo,                         "kilo",                            "Kilo Gateway",                     "KILO_API_KEY"},
		{ProviderID::Ollama,                       "ollama",                          "Ollama",                           "OLLAMA_API_KEY"},
		{ProviderID::LMStudio,                     "lmstudio",                        "LM Studio",                        "LMSTUDIO_API_KEY"},
		{ProviderID::LLAMACPP,                     "llamacpp",                        "llama.cpp",                        "LLAMACPP_API_KEY"},
	};
	return provider_info;
}

ProviderID provider_id(std::string_view name)
{
	for (auto const &info : complete_provider_table()) {
		if (info.tag == name) {
			return info.id;
		}
	}
	return ProviderID::Invalid;
}

ProviderID api_compatibility(ProviderID pid)
{
	switch (pid) {
	// case ProviderID::OpenAI:
	case ProviderID::OpenAI_responses:
	case ProviderID::Anthropic:
	case ProviderID::Google:
		return pid;
	default:
		return ProviderID::OpenAI_chat_completions;
	}
}

bool is_endpoint_customizable(ProviderID pid)
{
	switch (pid) {
	case ProviderID::Custom:
	case ProviderID::Ollama:
	case ProviderID::LMStudio:
	case ProviderID::LLAMACPP:
		return true;
	}
	return false;
}

/**
 * @brief ユーザー向けに提示するAIモデルのプリセットリストを返す。
 * @return プリセットモデルのベクタへの参照。
 */
std::vector<Model> const &ai_model_presets()
{
	static const std::vector<Model> preset_models = {
		{ProviderID::OpenAI_responses, "gpt-5.6-terra"},
		{ProviderID::Anthropic,        "claude-sonnet-5-5"},
		{ProviderID::Google,           "gemini-3.8-flash"},
		{ProviderID::DeepSeek,         "deepseek-flash"},
		{ProviderID::MoonshotAI,       "kimi-k2.7-code"},
		{ProviderID::XAI,              "grok-latest"},
		{ProviderID::PFN,              "plamo-3.0-prime"},
		{ProviderID::Sakura,           "sakura:gpt-oss-120b"},
		{ProviderID::Cloudflare,       "cloudflare:openai/gpt-6-luna"},
		{ProviderID::OpenRouter,       "openrouter:google/gemma-4-26b-a4b-it:free"},
		{ProviderID::OrcaRouter,       "orcarouter:deepseek/deepseek-v4.1-flash-free"},
		{ProviderID::Requesty,         "requesty:google/gemma-4-31b-it"},
		{ProviderID::Merge,            "merge:openai/gpt-5.6-terra"},
		{ProviderID::Kilo,             "kilo:anthropic/claude-sonnet-5.5"},
		{ProviderID::Ollama,           "ollama:///gemma4"},
		{ProviderID::LMStudio,         "lmstudio:///meta-llama-3-8b-instruct"},
		{ProviderID::LLAMACPP,         "llamacpp://localhost:8080/"},
	};
	return preset_models;
}

/**
 * @brief ユーザー向けに提示するAIプロバイダIDのリストを返す。
 * @note Unknown は含むが、placeholder エントリは含まない。
 * @return AIプロバイダIDのベクタへの参照。
 */
std::vector<ProviderID> const &ai_provider_id_list_for_present_to_users()
{
	static std::vector<ProviderID> providers = {
		ProviderID::Custom,
		ProviderID::OpenAI_responses,
		ProviderID::OpenAI_chat_completions,
		ProviderID::Anthropic,
		ProviderID::Google,
		ProviderID::DeepSeek,
		ProviderID::MoonshotAI,
		ProviderID::XAI,
		ProviderID::PFN,
		ProviderID::Sakura,
		ProviderID::Cloudflare,
		ProviderID::OpenRouter,
		ProviderID::OrcaRouter,
		ProviderID::Requesty,
		ProviderID::Merge,
		ProviderID::Kilo,
		ProviderID::Ollama,
		ProviderID::LMStudio,
		ProviderID::LLAMACPP,
	};
	return providers;
}

/**
 * @brief モデル名の文字列パターンからModelオブジェクトを生成する。
 * @param name モデル名またはURIを表す文字列。
 * @return 対応するAIプロバイダに紐付いたModelオブジェクト。パターン不一致の場合は空のModelを返す。
 */
Model Model::from_name(std::string const &name)
{
	struct Item {
		ProviderID provider;
		char const *regex;
		Item(ProviderID ai, char const *re)
			: provider(ai), regex(re)
		{}
	};
	static const std::vector<Item> items = {
		{ProviderID::OpenAI_responses, "^gpt-"},
		{ProviderID::Anthropic, "^claude-"},
		{ProviderID::Google, "^gemini-"},
		{ProviderID::DeepSeek, "^deepseek-"},
		{ProviderID::MoonshotAI, "^kimi-"},
		{ProviderID::XAI, "^grok-"},
		{ProviderID::PFN, "^plamo-"},
		{ProviderID::Sakura, "^sakura:"},
		{ProviderID::Cloudflare, "^cloudflare:"},
		{ProviderID::OpenRouter, "^openrouter:"},
		{ProviderID::OrcaRouter, "^orcarouter:"},
		{ProviderID::Requesty, "^requesty:"},
		{ProviderID::Merge, "^merge:"},
		{ProviderID::Kilo, "^kilo:"},
		{ProviderID::Ollama, "^ollama://"},
		{ProviderID::LMStudio, "^lmstudio://"},
		{ProviderID::LLAMACPP, "^llamacpp://"},
	};
	for (auto const &item : items) {
		std::regex re(item.regex);
		if (std::regex_search(name, re)) {
			return Model{item.provider, name};
		}
	}
	return {};
}

static HostPort parse_authority(const std::string &authority, int default_port)
{
	if (authority.empty() || authority.back() == ':' ||
			authority.find_first_of("@/?#") != std::string::npos) return {};
	QUrl url(QString::fromStdString("http://" + authority), QUrl::StrictMode);
	if (!url.isValid() || url.host().isEmpty()) return {};
	int port = url.port(default_port);
	if (port < 1 || port > 65535) return {};
	return {url.host().toStdString(), port};
}

static HostPort parse_model_authority(ProviderID provider, std::string &model_name)
{
	if (provider == ProviderID::Custom) return {};

	HostPort hostport;
	auto Parse = [&](std::string const &prefix, int port, bool local = false){
		if (!misc::starts_with(model_name, prefix)) return false;
		model_name.erase(0, prefix.size());
		if (!local) {
			hostport.port = port;
			return true;
		}
		auto slash = model_name.find('/');
		auto authority = model_name.substr(0, slash);
		model_name = slash == std::string::npos ? std::string{} : model_name.substr(slash + 1);
		hostport = authority.empty() ? HostPort{"localhost", port} : parse_authority(authority, port);
		return true;
	};

	if (Parse("cloudflare:", 443)) return hostport;
	if (Parse("openrouter:", 443)) return hostport;
	if (Parse("orcarouter:", 443)) return hostport;
	if (Parse("requesty:", 443)) return hostport;
	if (Parse("merge:", 443)) return hostport;
	if (Parse("kilo:", 443)) return hostport;
	if (Parse("ollama://", 11434, true)) return hostport;
	if (Parse("lmstudio://", 1234, true)) return hostport;
	if (Parse("llamacpp://", 8080, true)) return hostport;
	switch (provider) {
	case ProviderID::Ollama: return {"localhost", 11434};
	case ProviderID::LMStudio: return {"localhost", 1234};
	case ProviderID::LLAMACPP: return {"localhost", 8080};
	default: return {};
	}
}

void Model::parse_model(const std::string &model_uri)
{
	model_uri_.string = model_uri;
	model_name_ = model_uri;
	uri_hostport_ = parse_model_authority(provider_id(), model_name_);
	if (endpoint_url_.empty()) hostport_ = uri_hostport_;
}

static EndpointError validate_endpoint_url(std::string_view url, const QUrl &parsed)
{
	if (url.empty()) return EndpointError::MissingUrl;
	if (url.find('\0') != std::string_view::npos) return EndpointError::InvalidUrl;
	const auto scheme_end = url.find("://");
	if (scheme_end == std::string_view::npos || (parsed.scheme() != "http" && parsed.scheme() != "https")) {
		return EndpointError::InvalidScheme;
	}

	const auto start = scheme_end + 3;
	const auto authority = url.substr(start, url.find_first_of("/?#", start) - start);
	if (authority.empty()) return EndpointError::MissingHost;
	if (authority.find('@') != std::string_view::npos) return EndpointError::UserInfo;

	auto port_separator = authority.find(':');
	if (authority.front() == '[') {
		const auto end = authority.find(']');
		if (end == std::string_view::npos) return EndpointError::InvalidHost;
		port_separator = end + 1 < authority.size() ? end + 1 : std::string_view::npos;
		if (port_separator != std::string_view::npos && authority[port_separator] != ':') return EndpointError::InvalidHost;
	} else if (port_separator != authority.rfind(':')) {
		return EndpointError::InvalidHost;
	}
	if (port_separator == 0) return EndpointError::MissingHost;
	if (port_separator != std::string_view::npos) {
		const auto port = authority.substr(port_separator + 1);
		unsigned value = 0;
		const auto end = port.data() + port.size();
		const auto conversion = std::from_chars(port.data(), end, value);
		if (conversion.ec != std::errc{} || conversion.ptr != end || value == 0 || value > 65535) return EndpointError::InvalidPort;
	}
	if (parsed.host().isEmpty()) return EndpointError::InvalidHost;
	return parsed.isValid() ? EndpointError::None : EndpointError::InvalidUrl;
}

HostPort parse_host_port(const std::string &url)
{
	const QUrl parsed(QString::fromStdString(url), QUrl::StrictMode);
	if (validate_endpoint_url(url, parsed) != EndpointError::None) return {};
	return {parsed.host().toStdString(), parsed.port(parsed.scheme() == "https" ? 443 : 80)};
}

void Model::set_endpoint_url(const std::string &url)
{
	endpoint_url_ = url;
	hostport_ = endpoint_url_.empty() ? uri_hostport_ : parse_host_port(endpoint_url_);
}

/**
 * @brief AIプロバイダIDに対応するプロバイダ情報を返す。
 * @param id 検索対象のAIプロバイダID。
 * @return 対応する ProviderInfo へのポインタ。見つからない場合は Invalid エントリを返す。
 */
ProviderInfo const *provider_info(ProviderID id)
{
	std::vector<ProviderInfo> const &vec = complete_provider_table();
	for (auto const &p : vec) {
		if (p.id == id) {
			return &p;
		}
	}
	return &vec[0]; // Invalid
}

/**
 * @brief AIプロバイダとモデルURIからModelオブジェクトを構築する。
 * @param provider AIプロバイダID。
 * @param model_uri モデルのURI文字列。
 */
Model::Model(ProviderID provider, std::string const &model_uri)
{
	provider_info_ = provider_info(provider);
	parse_model(model_uri);
}

static std::string append_url_path(const std::string &base, const std::string &suffix)
{
	QUrl url(QString::fromStdString(base), QUrl::StrictMode);
	if (!url.isValid() || url.host().isEmpty()) return {};
	QString path = url.path(QUrl::FullyEncoded);
	if (!path.endsWith('/')) path += '/';
	QString tail = QString::fromStdString(suffix);
	while (tail.startsWith('/')) tail.remove(0, 1);
	if (tail.isEmpty()) return url.toEncoded().toStdString();
	url.setPath(path + tail, QUrl::StrictMode);
	return url.isValid() ? url.toEncoded().toStdString() : std::string{};
}

static std::string set_url_query_item(const std::string &base, const QString &key, const std::string &value)
{
	QUrl url(QString::fromStdString(base), QUrl::StrictMode);
	if (!url.isValid() || url.host().isEmpty()) return {};
	QUrlQuery query(url);
	query.removeAllQueryItems(key);
	query.addQueryItem(key, QString::fromLatin1(QUrl::toPercentEncoding(QString::fromStdString(value))));
	url.setQuery(query);
	return url.isValid() ? url.toEncoded().toStdString() : std::string{};
}

static bool host_matches(const QUrl &url, const QString &domain)
{
	return url.isValid() && (url.host() == domain || url.host().endsWith('.' + domain));
}

static bool host_matches(const std::string &base, const QString &domain)
{
	return host_matches(QUrl(QString::fromStdString(base), QUrl::StrictMode), domain);
}

static QString path_without_trailing_slashes(QString path)
{
	while (path.endsWith('/')) path.chop(1);
	return path;
}

static QUrl google_api_base_url(QUrl url)
{
	const auto path = url.path(QUrl::FullyEncoded);
	auto models = path.indexOf("/models/");
	if (models < 0) {
		const auto trimmed_path = path_without_trailing_slashes(path);
		if (trimmed_path.endsWith("/models")) models = trimmed_path.lastIndexOf('/');
	}
	if (models >= 0) url.setPath(path.left(models + 1), QUrl::StrictMode);
	return url;
}

static constexpr std::string_view cloudflare_account_placeholder = "{{ACCOUNT}}";

static EndpointError cloudflare_account(const Credential &cred, std::string_view &account)
{
	const auto separator = cred.api_key.find(':');
	if (separator == std::string::npos || separator == 0 || separator + 1 == cred.api_key.size()) {
		return EndpointError::MissingCloudflareCredential;
	}
	account = std::string_view(cred.api_key).substr(0, separator);
	if (account.size() != 32 || account.find_first_not_of("0123456789abcdefABCDEF") != std::string_view::npos) {
		return EndpointError::InvalidCloudflareAccount;
	}
	return EndpointError::None;
}

static std::string cloudflare_url_with_account(std::string url, std::string_view account)
{
	static constexpr std::string_view accounts_path = "/client/v4/accounts/";
	const auto scheme = url.find("://");
	if (scheme == std::string::npos) return {};
	const auto path = url.find_first_of("/?#", scheme + 3);
	if (path == std::string::npos || !std::string_view(url).substr(path).starts_with(accounts_path)) return {};
	const auto placeholder = path + accounts_path.size();
	const auto after_placeholder = placeholder + cloudflare_account_placeholder.size();
	if (!std::string_view(url).substr(placeholder).starts_with(cloudflare_account_placeholder) ||
			after_placeholder >= url.size() || url[after_placeholder] != '/' ||
			url.find(cloudflare_account_placeholder, after_placeholder) != std::string::npos) return {};

	url.replace(placeholder, cloudflare_account_placeholder.size(), account);
	QUrl parsed(QString::fromStdString(url), QUrl::StrictMode);
	if (parsed.scheme() != "https" || !host_matches(parsed, "cloudflare.com") ||
			validate_endpoint_url(url, parsed) != EndpointError::None) return {};
	return parsed.toEncoded().toStdString();
}

struct _ApiBaseUrl : public AbstractVisitor<std::string> {
	Model model_;

	_ApiBaseUrl(Model const &model)
		: model_(model)
	{}

	std::string _open_ai()
	{
		return "https://api.openai.com/v1/";
	}
	std::string _generic_host_and_port()
	{
		if (model_.host().empty() || model_.port() <= 0 || model_.port() > 65535) return {};
		QUrl url;
		url.setScheme("http");
		url.setHost(QString::fromStdString(model_.host()));
		url.setPort(model_.port());
		url.setPath("/");
		return url.isValid() ? url.toEncoded().toStdString() : std::string{};
	}

	std::string case_Custom()
	{
		return _generic_host_and_port();
	}
	std::string case_OpenAI()
	{
		return _open_ai();
	}
	std::string case_OpenAI_responses()
	{
		return _open_ai();
	}
	std::string case_OpenAI_chat_completions()
	{
		return _open_ai();
	}
	std::string case_Anthropic()
	{
		return "https://api.anthropic.com/v1/";
	}
	std::string case_Google()
	{
		return "https://generativelanguage.googleapis.com/v1beta/";
	}
	std::string case_XAI()
	{
		return "https://api.x.ai/v1/";
	}
	std::string case_PFN()
	{
		return "https://api.platform.preferredai.jp/v1/";
	}
	std::string case_MoonshotAI()
	{
		return "https://api.moonshot.ai/v1/";
	}
	std::string case_Sakura()
	{
		return "https://api.ai.sakura.ad.jp/v1/";
	}
	std::string case_Cloudflare()
	{
		return "https://api.cloudflare.com/client/v4/accounts/{{ACCOUNT}}/ai/run";
	}
	std::string case_DeepSeek()
	{
		return "https://api.deepseek.com/";
	}
	std::string case_OpenRouter()
	{
		return "https://openrouter.ai/api/v1/";
	}
	std::string case_OrcaRouter()
	{
		return "https://api.orcarouter.ai/v1/";
	}
	std::string case_Requesty()
	{
		return "https://router.requesty.ai/v1/";
	}
	std::string case_Merge()
	{
		return "https://api-gateway.merge.dev/v1/";
	}
	std::string case_Kilo()
	{
		return "https://ai-gateway.kilo.ai/api/v1/";
	}
	std::string case_Ollama()
	{
		return _generic_host_and_port();
	}
	std::string case_LMStudio()
	{
		return _generic_host_and_port();
	}
	std::string case_LLAMACPP()
	{
		return _generic_host_and_port();
	}
};

struct _MakeRequest : public AbstractVisitor<Request> {
	Model model_;
	Credential cred_;

	_MakeRequest(Model const &model, Credential const &cred)
		: model_(model)
		, cred_(cred)
	{}

	void set_authorization_bearer_cred(Request *r, Credential const &cred)
	{
		if (!cred.api_key.empty()) {
			r->header.push_back("Authorization: Bearer " + cred.api_key);
		}
	}

	std::string _endpoint_base_url()
	{
		return _ApiBaseUrl(model_).visit(model_.provider_id());
	}

	std::string _standard_api_suffix()
	{
		switch (model_.api_compatibility()) {
		// case ProviderID::OpenAI: // fallthru
		case ProviderID::OpenAI_responses:
			return "responses";
		case ProviderID::OpenAI_chat_completions:
			return "chat/completions";
		case ProviderID::Anthropic:
			return "messages";
		}
		return {};
	}
	std::string _generic_endpoint_url()
	{
		return append_url_path(_endpoint_base_url(), _standard_api_suffix());
	}
	
	
	Request case_Custom()
	{
		Request r;
		r.model_name = model_.model_name();
		set_authorization_bearer_cred(&r, cred_);
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		return r;
	}

	Request case_OpenAI()
	{
		Request r;
		r.model_name = model_.model_name();
		set_authorization_bearer_cred(&r, cred_);
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		return r;
	}

	Request case_OpenAI_responses()
	{
		return case_OpenAI();
	}

	Request case_OpenAI_chat_completions()
	{
		return case_OpenAI();
	}

	Request case_Anthropic()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		r.header.push_back("x-api-key: " + cred_.api_key);
		r.header.push_back("anthropic-version: 2023-06-01"); // ref. https://docs.anthropic.com/en/api/versioning
		return r;
	}

	Request case_Google()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.url_ = _endpoint_base_url();
		return r;
	}

	Request case_XAI()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}
	
	Request case_PFN()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}
	
	Request case_MoonshotAI()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}
	
	Request case_DeepSeek()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}
	
	Request case_Sakura()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}

	Request case_Cloudflare()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.url_ = _endpoint_base_url();
		
		auto i = cred_.api_key.find(':');
		if (i != std::string::npos && i + 1 < cred_.api_key.size()) {
			std::string key = cred_.api_key.substr(i + 1);
			r.header.push_back("Authorization: Bearer " + key);
		}
		return r;
	}

	Request case_OpenRouter()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}
	
	Request case_OrcaRouter()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}
	
	Request case_Requesty()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}
	
	Request case_Merge()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}
	
	Request case_Kilo()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.set_chat_endpoint_url(_generic_endpoint_url());
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}
	
	Request case_Ollama()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.url_ = _endpoint_base_url();
		r.endpoint.suffix_ = "api/generate";
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}

	Request case_LMStudio()
	{
		Request r;
		r.model_name = model_.model_name();
		r.endpoint.url_ = _endpoint_base_url();
		r.endpoint.suffix_ = "v1/completions";
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}

	Request case_LLAMACPP()
	{
		Request r;
		r.model_name = model_.request_model_name();
		r.endpoint.url_ = append_url_path(_endpoint_base_url(), "v1");
		r.endpoint.suffix_ = _standard_api_suffix();
		set_authorization_bearer_cred(&r, cred_);
		return r;
	}
};

/**
 * @brief 指定されたAIプロバイダ・モデル・認証情報からAPIリクエスト情報を生成する。
 * @param provider AIプロバイダID。
 * @param model 使用するAIモデル。
 * @param cred APIキー等の認証情報。
 * @return 生成されたRequestオブジェクト。
 */
Request make_request(ProviderID provider, const Model &model, Credential const &cred)
{
	const auto &endpoint_url = model.endpoint_url();
	const bool is_account_template = endpoint_url.find(cloudflare_account_placeholder) != std::string::npos;
	if (is_account_template) {
		// Validate saved templates even when the settings dialog has no credentials yet.
		if (provider != ProviderID::Cloudflare || cloudflare_url_with_account(endpoint_url, "account").empty()) {
			return {{}, {}, {}, EndpointError::InvalidCloudflareTemplate};
		}
	} else if (!endpoint_url.empty()) {
		const QUrl parsed(QString::fromStdString(endpoint_url), QUrl::StrictMode);
		const auto error = validate_endpoint_url(endpoint_url, parsed);
		if (error != EndpointError::None) return {{}, {}, {}, error};
	}

	const bool is_local = provider == ProviderID::Ollama || provider == ProviderID::LMStudio || provider == ProviderID::LLAMACPP;
	if (is_local && endpoint_url.empty() && (model.host().empty() || model.port() <= 0)) {
		// Local model URIs encode the endpoint authority ahead of the model name.
		const auto uri = model.model_uri().string;
		const auto scheme = uri.find("://");
		if (scheme != std::string::npos) {
			const auto start = scheme + 3;
			const auto authority = uri.substr(start, uri.find('/', start) - start);
			const auto base = "http://" + authority;
			auto error = validate_endpoint_url(base, QUrl(QString::fromStdString(base), QUrl::StrictMode));
			if (error != EndpointError::None) return {{}, {}, {}, error};
		}
		return {{}, {}, {}, EndpointError::MissingHost};
	}

	Request ret = _MakeRequest(model, cred).visit(provider);
	if (endpoint_url.empty()) {
		if (ret.endpoint.url_.empty()) ret.error = EndpointError::MissingUrl;
		return ret;
	}
	if (is_account_template) {
		ret.endpoint.url_ = endpoint_url;
		return ret;
	}

	const auto default_suffix = ret.endpoint.suffix_;
	const auto provider_suffix = provider == ProviderID::Ollama || provider == ProviderID::LMStudio
			? std::string_view(default_suffix) : std::string_view{};
	ret.endpoint.set_chat_endpoint_url(endpoint_url, provider_suffix);
	if (is_local && ret.endpoint.suffix_.empty()) {
		if (provider == ProviderID::LLAMACPP) {
			const QUrl parsed(QString::fromStdString(endpoint_url), QUrl::StrictMode);
			const auto path = path_without_trailing_slashes(parsed.path(QUrl::FullyEncoded));
			if (!path.endsWith("/v1")) ret.endpoint.url_ = append_url_path(endpoint_url, "v1");
		}
		ret.endpoint.suffix_ = default_suffix;
	}
	return ret;
}

void EndPoint::set_chat_endpoint_url(const std::string &url, std::string_view provider_suffix)
{
	url_ = url;
	suffix_.clear();

	QUrl parsed(QString::fromStdString(url), QUrl::StrictMode);
	if (!parsed.isValid()) return;

	if (host_matches(parsed, "googleapis.com")) {
		url_ = google_api_base_url(parsed).toEncoded().toStdString();
		return;
	}

	const auto path = parsed.path(QUrl::FullyEncoded);
	const auto trimmed_path = path_without_trailing_slashes(path);
	auto Split = [&](std::string_view suffix){
		const auto path_suffix = '/' + QString::fromUtf8(suffix.data(), suffix.size());
		if (!trimmed_path.endsWith(path_suffix)) return false;
		const auto split_at = trimmed_path.size() - path_suffix.size() + 1;
		parsed.setPath(path.left(split_at), QUrl::StrictMode);
		url_ = parsed.toEncoded().toStdString();
		suffix_ = path.mid(split_at).toStdString();
		return true;
	};
	if (!provider_suffix.empty() && Split(provider_suffix)) return;
	if (Split("chat/completions") || Split("responses")) return;
	Split("messages");
}

std::string EndPoint::url_chat(Model const &model, Credential const &cred, bool rewrite, std::optional<HostPort> hostport) const
{
	if (url_.find(cloudflare_account_placeholder) != std::string::npos) {
		if (!rewrite) return url_;
		std::string_view account;
		if (cloudflare_account(cred, account) != EndpointError::None) return {};
		return cloudflare_url_with_account(url_, account);
	}

	std::string url = url_;

	if (host_matches(url, "googleapis.com")) { // google special case
		const auto model_name = model.model_name();
		auto id = std::string_view(model_name);
		if (id.starts_with("models/")) id.remove_prefix(sizeof("models/") - 1);
		if (id.empty()) return {};
		const auto encoded = QUrl::toPercentEncoding(QString::fromUtf8(id.data(), id.size()));
		url = append_url_path(url, "models/" + encoded.toStdString() + ":generateContent");
		if (!cred.api_key.empty()) url = set_url_query_item(url, "key", cred.api_key);
	} else if (!suffix_.empty()) {
		url = append_url_path(url, suffix_);
	}

	if (hostport) {
		QUrl parsed(QString::fromStdString(url), QUrl::StrictMode);
		if (!parsed.isValid() || parsed.host().isEmpty()) return {};
		if (!hostport->host.empty()) parsed.setHost(QString::fromStdString(hostport->host));
		if (hostport->port < 0 || hostport->port > 65535) return {};
		if (hostport->port > 0) parsed.setPort(hostport->port);
		if (!parsed.isValid() || parsed.host().isEmpty()) return {};
		url = parsed.toEncoded().toStdString();
	}

	return url;
}

std::string EndPoint::url_models(const Model &model, Credential const &cred, const std::string &cursor) const
{
	const QUrl parsed(QString::fromStdString(url_), QUrl::StrictMode);
	if (!parsed.isValid() || parsed.host().isEmpty()) return {};

	const auto provider = model.provider_id();
	const auto path = path_without_trailing_slashes(parsed.path(QUrl::FullyEncoded));
	const bool google_host = host_matches(parsed, "googleapis.com");
	const bool google_api = google_host || model.api_compatibility() == ProviderID::Google;
	std::string base = url_;
	const char *route = "models";
	if (provider == ProviderID::Ollama) {
		route = path.endsWith("/api") ? "tags" : "api/tags";
	} else if (provider == ProviderID::LMStudio || provider == ProviderID::LLAMACPP) {
		if (!path.endsWith("/v1")) route = "v1/models";
	} else if (google_api && !google_host) {
		base = google_api_base_url(parsed).toEncoded().toStdString();
	}
	auto url = append_url_path(base, route);

	if (!cursor.empty()) {
		url = set_url_query_item(url, google_api ? "pageToken" : "cursor", cursor);
	}
	if (!cred.api_key.empty() && google_host) {
		url = set_url_query_item(url, "key", cred.api_key);
	}

	return url;
}

RequestUrl Request::request_url(EndPoint::Type type, const Model &model, const Credential &auth, const std::string &cursor) const
{
	if (error != EndpointError::None) return {{}, error};
	if (endpoint.url_.find(cloudflare_account_placeholder) != std::string::npos) {
		if (type == EndPoint::Type::Models) return {{}, EndpointError::UnsupportedCloudflareModelList};
		std::string_view account;
		const auto account_error = cloudflare_account(auth, account);
		if (account_error != EndpointError::None) return {{}, account_error};
	}
	if (type == EndPoint::Type::Chat && host_matches(endpoint.url_, "googleapis.com") &&
			(model.model_name().empty() || model.model_name() == "models/")) {
		return {{}, EndpointError::MissingGoogleModel};
	}
	auto url = endpoint.url(type, model, auth, cursor);
	if (url.empty()) return {{}, EndpointError::InvalidUrl};
	const auto url_error = validate_endpoint_url(url, QUrl(QString::fromStdString(url), QUrl::StrictMode));
	if (url_error != EndpointError::None) return {{}, url_error};
	return {std::move(url)};
}


std::string api_type_name(ProviderID id)
{
	switch (id) {
	// case ProviderID::OpenAI:
	case ProviderID::OpenAI_responses:
		return std::string(api_openai_responses_v1);
	case ProviderID::OpenAI_chat_completions:
		return std::string(api_openai_chat_completions_v1);
	case ProviderID::Anthropic:
		return std::string(api_anthropic_messages_v1);
	case ProviderID::Google:
		return std::string(api_google_gemini_v1);
	case ProviderID::Cloudflare:
		return std::string(api_cloudflare_gateway_v4);
	default: return {};
	}
}

std::optional<std::vector<ModelConf>> ModelConf::load(QWidget *, char const *path)
{
	QFile file(QString::fromUtf8(path));
	if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024) return std::nullopt;
	auto bytes = file.readAll();
	if (file.error() != QFile::NoError) return std::nullopt;
	
	std::vector<ModelConf> items;
	
	jstream::Reader r((char const *)bytes.constData(), bytes.size());
	while (r.next()) {
		if (r.match_start_object("{items{item{**")) {
			std::string provider;
			std::optional<std::string> model;
			std::string model_uri;
			std::string ep_url;
			ModelConf mc;
			r.nest([&](){
				if (r.match("@guid")) {
					mc.guid = r.string();
				} else if (r.match("@name")) {
					mc.name = r.string();
				} else if (r.match("@provider")) {
					provider = r.string();
				} else if (r.match("@api_type")) {
					mc.api_type = r.string();
				} else if (r.match("@model")) {
					model = r.string();
				} else if (r.match("@model_uri")) {
					model_uri = r.string();
				} else if (r.match("@endpoint_url")) {
					ep_url = r.string();
				} else if (r.match("@credential{symbol")) {
					mc.api_key_symbol = r.string();
				} else if (r.match("@credential{method")) {
					mc.api_key_method = r.string();
				}
			});
			{
				mc.model = Model(provider_id(provider), model_uri.empty() ? model.value_or("") : model_uri);
				if (!model_uri.empty() && model) mc.model.model_name_ = *model;
				mc.model.set_endpoint_url(ep_url);
				ProviderID at = parse_api_type(mc.api_type);
				if (at != ProviderID::Custom) {
					mc.model.api_compatibility_override = at;
				}
			}
			items.push_back(mc);
		}
	}
	if (r.has_error()) return std::nullopt;
	return items;
}

std::optional<std::string> ModelConf::to_json(std::vector<ModelConf> const &items)
{
	bool ok = true;
	jstream::Writer writer;
	std::set<std::string> guids;
	writer.object({}, [&](){
		writer.object("items", [&](){
			for (ModelConf const &conf : items) {
				if (conf.guid.empty() || !guids.insert(conf.guid).second || !conf.model.provider_info_ || conf.model.provider_id() == ProviderID::Invalid) {
					ok = false;
					break;
				}
				auto api = api_type_name(conf.model.api_compatibility());
				if (api.empty()) {
					ok = false;
					break;
				}
				writer.object("item", [&](){
					writer.string("guid", conf.guid);
					writer.string("name", conf.name);
					writer.string("provider", conf.model.provider_info_->tag);
					writer.string("api_type", api);
					writer.string("endpoint_url", conf.model.endpoint_url());
					writer.string("model", conf.model.model_name());
					writer.string("model_uri", conf.model.model_uri().string);
					writer.object("credential", [&](){
						writer.string("symbol", conf.api_key_symbol);
						writer.string("method", conf.api_key_method);
					});
				});
			}
		});
	});
	if (!ok) return std::nullopt;
	
	std::string json = writer;
	if (json.size() > 4 * 1024 * 1024) return std::nullopt;
	return json;
}

bool ModelConf::save(QWidget *, char const *path, std::vector<ModelConf> const &items)
{
	auto json = to_json(items);
	if (!json) return false;
	QSaveFile file(QString::fromUtf8(path));
	return file.open(QIODevice::WriteOnly) && file.write(json->data(), json->size()) == static_cast<qint64>(json->size()) && file.commit();
}

} // namespace GenerativeAI
