#ifndef GENERATIVEAI_H
#define GENERATIVEAI_H

#include <optional>
#include <string>
#include <string_view>
#include <vector>

class QWidget;

namespace GenerativeAI {

enum class ProviderID {
	Invalid,
	Custom,
	// OpenAI,
	OpenAI_responses,
	OpenAI_chat_completions,
	Anthropic,
	Google,
	DeepSeek,
	MoonshotAI,
	XAI,
	PFN,
	Sakura,
	Cloudflare, // experimental
	OpenRouter,
	OrcaRouter,
	Requesty,
	Merge,
	Kilo,
	Ollama, // experimental
	LMStudio, // experimental
	LLAMACPP, // experimental
};

template <typename T> class AbstractVisitor {
public:
	virtual ~AbstractVisitor() = default;

	virtual T case_Custom() = 0;
	// virtual T case_OpenAI() {return {};} // placeholder
	virtual T case_OpenAI_responses() = 0;
	virtual T case_OpenAI_chat_completions() = 0;
	virtual T case_Anthropic() = 0;
	virtual T case_Google() = 0;
	virtual T case_DeepSeek() = 0;
	virtual T case_MoonshotAI() = 0;
	virtual T case_XAI() = 0;
	virtual T case_PFN() = 0;
	virtual T case_Sakura() = 0;
	virtual T case_Cloudflare() = 0;
	virtual T case_OpenRouter() = 0;
	virtual T case_OrcaRouter() = 0;
	virtual T case_Requesty() = 0;
	virtual T case_Merge() = 0;
	virtual T case_Kilo() = 0;
	virtual T case_Ollama() = 0;
	virtual T case_LMStudio() = 0;
	virtual T case_LLAMACPP() = 0;

	T visit(ProviderID provider)
	{
		switch (provider) {
		case ProviderID::Custom:                  return case_Custom();
		// case ProviderID::OpenAI:                  return case_OpenAI();
		case ProviderID::OpenAI_responses:        return case_OpenAI_responses();
		case ProviderID::OpenAI_chat_completions: return case_OpenAI_chat_completions();
		case ProviderID::Anthropic:               return case_Anthropic();
		case ProviderID::Google:                  return case_Google();
		case ProviderID::DeepSeek:                return case_DeepSeek();
		case ProviderID::MoonshotAI:              return case_MoonshotAI();
		case ProviderID::XAI:                     return case_XAI();
		case ProviderID::PFN:                     return case_PFN();
		case ProviderID::Sakura:                  return case_Sakura();
		case ProviderID::Cloudflare:              return case_Cloudflare();
		case ProviderID::OpenRouter:              return case_OpenRouter();
		case ProviderID::OrcaRouter:              return case_OrcaRouter();
		case ProviderID::Requesty:                return case_Requesty();
		case ProviderID::Merge:                   return case_Merge();
		case ProviderID::Kilo:                    return case_Kilo();
		case ProviderID::Ollama:                  return case_Ollama();
		case ProviderID::LMStudio:                return case_LMStudio();
		case ProviderID::LLAMACPP:                return case_LLAMACPP();
		}
		return case_Custom();
	}
};

static constexpr std::string_view api_openai_chat_completions_v1 = "openai_chat_completions_v1";
static constexpr std::string_view api_openai_responses_v1 = "openai_responses_v1";
static constexpr std::string_view api_anthropic_messages_v1 = "anthropic_messages_v1";
static constexpr std::string_view api_google_gemini_v1 = "google_gemini_v1";
static constexpr std::string_view api_cloudflare_gateway_v4 = "cloudflare_gateway_v4";

static inline ProviderID parse_api_type(std::string_view at)
{
	if (at == api_openai_chat_completions_v1) {
		return ProviderID::OpenAI_chat_completions;
	} else if (at == api_openai_responses_v1) {
		return ProviderID::OpenAI_responses;
	} else if (at == api_anthropic_messages_v1) {
		return ProviderID::Anthropic;
	} else if (at == api_google_gemini_v1) {
		return ProviderID::Google;
	} else if (at == api_cloudflare_gateway_v4) {
		return ProviderID::Cloudflare;
	}
	return ProviderID::Custom;
}

static constexpr std::string_view key_store_environment = "environment";
static constexpr std::string_view key_store_encryption = "encryption";

struct ProviderInfo {
	ProviderID id; // 識別ID (整数)
	std::string tag; // 識別用タグ (小文字、ハイフン区切り)
	std::string description; // UI表示用説明文
	std::string env_name; // 環境変数名 (UPPER_SNAKE_CASE_API_KEY)
};

ProviderID api_compatibility(ProviderID pid);
bool is_endpoint_customizable(ProviderID pid);
std::string api_type_name(ProviderID id);
std::vector<ProviderInfo> const &complete_provider_table();
const ProviderInfo *provider_info(ProviderID id);

struct Credential {
	std::string api_key;
};

class ModelURI {
public:
	std::string string;
	ModelURI() = default;
	explicit ModelURI(std::string const &s)
		: string(s)
	{
	}
};

struct HostPort {
	std::string host;
	int port = 0;
};

struct Model {
	ModelURI model_uri_;
	ProviderInfo const *provider_info_;
	std::optional<ProviderID> api_compatibility_override;
	std::string reasoning_effort_;
	
	std::string model_name_;
	HostPort hostport_;
	std::string endpoint_url_;
	
	Model()
		: provider_info_(provider_info(ProviderID::Invalid))
	{}
	Model(ProviderID provider, const std::string &model_uri);
	void operator = (std::string const &) = delete;

	explicit operator bool () const
	{
		return provider_info_ && provider_info_->id != ProviderID::Invalid;
	}

	void parse_model(std::string const &model_uri);
	char const *reasoning_effort() const
	{
#if 0
		return "none";
		return "low";
		return "medium";
		return "high";
		return "xhigh";
		return "max";
#endif
		if (reasoning_effort_.empty()) {
			return nullptr; // default
		}
		return reasoning_effort_.c_str();
	}

	ProviderID provider_id() const
	{
		return provider_info_ ? provider_info_->id : ProviderID::Invalid;
	}
	
	std::string provider_description() const
	{
		if (provider_info_) {
			return provider_info_->description;
		}
		return {};
	}
	
	ModelURI model_uri() const
	{
		return model_uri_;
	}

	std::string model_name() const
	{
		return model_name_;
	}

	std::string request_model_name() const
	{
		if (model_name_.empty() && provider_id() == ProviderID::LLAMACPP) return "default";
		return model_name_;
	}

	std::string host() const
	{
		return hostport_.host;
	}

	int port() const
	{
		return hostport_.port;
	}

	std::string env_name() const
	{
		return provider_info_ ? provider_info_->env_name : "";
	}

	ProviderID api_compatibility() const
	{
		if (api_compatibility_override) {
			return *api_compatibility_override;
		}
		ProviderID pid = provider_id();
		return GenerativeAI::api_compatibility(pid);
	}

	std::string const &endpoint_url() const
	{
		return endpoint_url_;
	}
	void set_endpoint_url(std::string const &url);

	static Model from_name(std::string const &name);
	static std::string default_model();

private:
	HostPort uri_hostport_;
};

static inline bool operator == (ModelURI const &a, ModelURI const &b)
{
	return a.string == b.string;
}

struct ModelConf {
	std::string guid;
	std::string name;
	std::string api_type;
	std::string api_key_symbol;
	std::string api_key_method;
	GenerativeAI::Model model;
	
	static std::optional<std::vector<ModelConf>> load(QWidget *parent, char const *path);
	static bool save(QWidget *parent, const char *path, std::vector<ModelConf> const &items);
	static std::optional<std::string> to_json(std::vector<ModelConf> const &items);
};

struct EndPoint {
	enum class Type {
		None,
		Chat,
		Models,
	};
	std::string url_;
	std::string suffix_;
	EndPoint() = default;
	void set_chat_endpoint_url(std::string const &url, std::string_view provider_suffix = {});
	std::string url_chat(const Model &model, const Credential &cred, bool rewrite, std::optional<HostPort> hostport = {}) const;
	std::string url_models(const Model &model, const Credential &cred, const std::string &cursor) const;
	std::string url(Type type, Model const &model, Credential const &cred, std::string const &cursor) const
	{
		switch (type) {
		case Type::Chat:
			return url_chat(model, cred, true);
		case Type::Models:
			return url_models(model, cred, cursor);
		}
		return url_;
	}
};

enum class EndpointError {
	None,
	MissingUrl,
	InvalidScheme,
	MissingHost,
	InvalidHost,
	InvalidPort,
	UserInfo,
	InvalidUrl,
	InvalidCloudflareTemplate,
	MissingCloudflareCredential,
	InvalidCloudflareAccount,
	MissingGoogleModel,
	UnsupportedCloudflareModelList,
};

struct RequestUrl {
	std::string url;
	EndpointError error = EndpointError::None;
};

struct Request {
	EndPoint endpoint;
	std::string model_name;
	std::vector<std::string> header;
	EndpointError error = EndpointError::None;

	RequestUrl request_url(EndPoint::Type type, const Model &model, const Credential &auth, const std::string &cursor = {}) const;
};

Request make_request(ProviderID provider, Model const &model, Credential const &auth);

std::vector<Model> const &ai_model_presets();
std::vector<GenerativeAI::ProviderID> const &ai_provider_id_list_for_present_to_users();

} // namespace GenerativeAI

#endif // GENERATIVEAI_H
