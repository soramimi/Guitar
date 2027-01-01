
#include <ai/AiApiBridge.h>
#include <ai/CommitMessageGenerator.h>
#include <QCoreApplication>
#include "Logger.h"
#include <common/jstream.h>
#include <common/misc.h>
#include <inet/httpstatus.h>
#include "AiHttp.h"
#include <inet/inetclient.h>
#include <subprojects/FileTypePlugin/src/FileTypeInterface.h>
#include <subprojects/IncrementalSearchPlugin/src/IncrementalSearch.h>
#include <subprojects/IncrementalSearchPlugin/src/IncrementalSearchInterface.h>
#include <subprojects/OnePasswordPlugin/src/OnePassword.h>
#include <subprojects/OnePasswordPlugin/src/OnePasswordInterface.h>
#include <set>
#include "inet/webclient.h"
#include "inet/httpstatus.h"

#ifdef APP_GUITAR
#include <QMessageBox>
#include "ApplicationGlobal.h"
#endif

// Set to 0 to use WebClient for debugging.
#ifndef USE_AI_HTTP
#define USE_AI_HTTP 1
#endif

#if !USE_AI_HTTP
#include <QThread>
#include <future>

namespace {

// Keep the socket client independent of Qt. On the Qt main thread the caller
// must still be able to deliver cancellation while this synchronous API waits.
int web_request(WebClient &client, InetClient::Request const &request, InetClient::Post const *post,
                WebClient::RequestOption const &options)
{
	auto transfer = [&] {
		return post ? client.post(request, post, options) : client.get(request, options);
	};
	auto app = QCoreApplication::instance();
	if (!app || app->thread() != QThread::currentThread()) return transfer();

	QEventLoop loop;
	std::packaged_task<int()> task(transfer);
	auto result = task.get_future();
	std::unique_ptr<QThread> worker(QThread::create([&] { task(); }));
	QObject::connect(worker.get(), &QThread::finished, &loop, &QEventLoop::quit, Qt::QueuedConnection);
	worker->start();
	loop.exec();
	if (result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) options.cancelled->store(true);
	worker->wait();
	return result.get();
}

std::pair<GenerativeAI::TransportError, QString> web_error(InetClient::Error const &error, int timeout_ms)
{
	using Code = InetClient::Error;
	using Kind = GenerativeAI::TransportError;
	switch (error.code()) {
	case Code::Cancelled:
		return {Kind::Cancelled, AiHttp::tr("The request was cancelled.")};
	case Code::Timeout:
		return {Kind::Timeout, AiHttp::tr("The request timed out after %1 s.").arg(timeout_ms / 1000.0)};
	case Code::ResponseTooLarge:
		return {Kind::ResponseTooLarge, AiHttp::tr("The response exceeded the 4 MiB limit.")};
	case Code::ProxyAuthenticationRequired:
		return {Kind::Network, AiHttp::tr("Proxy authentication is required.")};
	case Code::ResolveFailed:
		return {Kind::Network, AiHttp::tr("Could not resolve the server name.")};
	case Code::ConnectionRefused:
		return {Kind::Network, AiHttp::tr("The server refused the connection.")};
	default:
		break;
	}
	if (error.stage() == Code::Stage::Handshake) {
		return {Kind::Network, AiHttp::tr("TLS handshake failed. Check the server certificate.")};
	}
	return {Kind::Network, AiHttp::tr("Network request failed.")};
}

} // namespace
#endif

struct AiApiBridge::Private {
	int timeout_seconds = GenerativeAI::default_timeout_seconds;
	GenerativeAI::Model ai_model;
	GenerativeAI::Credential ai_credential;
	std::string system_role;
	std::shared_ptr<AbstractInetClient> http_;

	std::shared_ptr<std::atomic_bool> cancelled;

};

/**
 * @brief コンストラクタ。アプリ設定からAIモデルを初期化する。
 */
#ifdef APP_GUITAR
// GenerativeAI::Credential global_get_ai_credential(GenerativeAI::Model const &model)
// {
// 	return global->get_ai_credential(model);
// }
std::shared_ptr<AbstractInetClient> global_inet_client()
{
	return global->inet_client();
}

AiApiBridge::AiApiBridge()
	: m(new Private)
{
}

AiApiBridge::AiApiBridge(GenerativeAI::Model model, GenerativeAI::Credential cred)
	: m(new Private)
{
	set_ai_model(model, cred);
}

#else
// GenerativeAI::Model global_appsettings_ai_model();
// GenerativeAI::Credential global_get_ai_credential(GenerativeAI::Model const &model);
std::shared_ptr<AbstractInetClient> global_inet_client();

AiApiBridge::AiApiBridge()
	: m(new Private)
{
}
#endif

AiApiBridge::~AiApiBridge()
{
	delete m;
}

/**
 * @brief AIプロバイダーごとのJSONレスポンスを解析するビジタークラス。
 *
 * GenerativeAI::AbstractVisitor を継承し、プロバイダーの種類に応じた
 * JSONパス走査ロジックを各 case_* メソッドで実装する。
 */
struct AiChatResponseParser : public GenerativeAI::AbstractVisitor<AiResult> {
	GenerativeAI::Model model;
	jstream::Reader reader;
	AiChatResponseParser(GenerativeAI::Model model, std::string_view const &in)
		: model(model)
		, reader(in.data(), in.data() + in.size())
	{}

	/**
	 * @brief OpenAI Chat Completions 形式のレスポンスを解析する。
	 *
	 * DeepSeek / OpenRouter / LM Studio / llama.cpp など、
	 * OpenAI 互換 API を使うプロバイダーで共通利用する。
	 * @return 解析結果
	 */
	AiResult parse_openai_chat_completions_format()
	{
		AiResult ret(model.api_compatibility());
		while (reader.next()) {
			if (reader.match("{id")) {
				ret.d.ex.id = reader.string();
			} else if (reader.match("{model")) {
				ret.d.ex.model = reader.string();
			} else if (reader.match("{object")) {
				// "chat.completion" または "text_completion" なら正常完了
				if (reader.string() == "chat.completion" || reader.string() == "text_completion") {
					ret.d.completed = true;
				}
			} else if (reader.match("{choices[**")) {
				reader.nest();
				AiResponseEx::OpenAiChoice choice;
				do {
					if (reader.match("{choices[{message{content")) {
						ret.d.content = reader.string();
					} else if (reader.match("{choices[{index")) {
						choice.index = reader.number();
					} else if (reader.match("{choices[{message{role")) {
						choice.message.role = reader.string();
					} else if (reader.match("{choices[{message{content")) {
						choice.message.content = reader.string();
					} else if (reader.match("{choices[{message{refusal")) {
						if (!reader.isnull()) {
							ret.d.error_message = reader.string();
						}
					} else if (reader.match("{choices[{message{tool_calls[**")) {
						reader.nest();
						AiResponseEx::OpenAiChoice::Message::ToolCall toolcall;
						do {
							if (reader.match("{choices[{message{tool_calls[{id")) {
								toolcall.id = reader.string();
							} else if (reader.match("{choices[{message{tool_calls[{type")) {
								toolcall.type = reader.string();
							} else if (reader.match("{choices[{message{tool_calls[{function{name")) {
								toolcall.function.name = reader.string();
							} else if (reader.match("{choices[{message{tool_calls[{function{arguments")) {
								toolcall.function.arguments = reader.string();
							}
						} while (reader.next());
						choice.message.tool_calls.push_back(std::move(toolcall));
					} else if (reader.match("{choices[{finish_reason")) {
						choice.finish_reason = reader.string();
					}
				} while (reader.next());
				ret.d.ex.openai.choices.push_back(std::move(choice));
			} else if (reader.match("{choices[{message{content")) {
				ret.d.content = reader.string();
			} else if (reader.match("{error{type")) {
				ret.d.error_status = reader.string();
				ret.d.completed = false;
			} else if (reader.match("{error{message")) {
				ret.d.error_message = reader.string();
				ret.d.completed = false;
			}
		}
		return ret;
	}

	/// 未知プロバイダー：空の結果を返す
	AiResult case_Custom()
	{
		auto api = model.api_compatibility();
		switch (api) {
		case GenerativeAI::ProviderID::OpenAI_responses:
			return parse_responses(api);
		case GenerativeAI::ProviderID::Anthropic:
			return case_Anthropic();
		default:
			return parse_openai_chat_completions_format();
		}
		return {};
	}

	/**
	 * @brief OpenAI Responses API 形式のレスポンスを解析する。
	 * @return 解析結果
	 */
	AiResult case_OpenAI_responses()
	{
		AiResult ret(model.api_compatibility());
		ret = parse_responses(GenerativeAI::ProviderID::OpenAI_responses);
		return ret;
	}

	/// OpenAI Chat Completions 形式（共通実装に委譲）
	AiResult case_OpenAI_chat_completions()
	{
		return parse_openai_chat_completions_format();
	}

	/**
	 * @brief Anthropic Claude のレスポンスを解析する。
	 * @return 解析結果
	 */
	AiResult parse_responses(GenerativeAI::ProviderID provider_id)
	{
		AiResult ret(model.api_compatibility());
		ret.d.ex.api_id = provider_id;
		while (reader.next()) {
			if (reader.match("{model")) {
				ret.d.ex.model = reader.string();
			} else if (reader.match("{id")) {
				ret.d.ex.id = reader.string();
			} else if (reader.match("{type")) {
				ret.d.ex.anthropic.type = reader.string();
				if (ret.d.ex.anthropic.type == "error") {
					ret.d.completed = false;
				}
			} else if (reader.match("{role")) {
				ret.d.ex.anthropic.role = reader.string();
			} else if (reader.match("{object")) {
				ret.d.ex.openai.object = reader.string();
			} else if (reader.match("{status")) {
				ret.d.ex.openai.status = reader.string();
				if (ret.d.ex.openai.status == "completed") {
					ret.d.completed = true;
				}
			} else if (reader.match_end_array("{content")) { // catch the end of content array
				std::string_view array_json = reader.extract(); // extract the entire array as JSON string
				assert(array_json.front() == '[' && array_json.back() == ']');
				if (!ret.d.ex.anthropic.content.empty()) {
					ret.d.ex.anthropic.content.back().content_json = array_json;
				}
			} else if (reader.match("{content[{**")) {
				reader.nest();
				AiResponseEx::AnthropicContentItem item;
				do {
					if (reader.match("{content[{type")) {
						item.type = reader.string();
					} else if (reader.match("{content[{text")) {
						item.text = reader.string();
					} else if (reader.match("{content[{id")) {
						item.id = reader.string();
					} else if (reader.match("{content[{name")) {
						item.name = reader.string();
					} else if (reader.match("{content[{caller{type")) {
						item.caller_type = reader.string();
					}
				} while (reader.next());
				ret.d.ex.anthropic.content.push_back(std::move(item));
			} else if (reader.match("{output[{**")) {
				reader.nest();
				AiResponseEx::OpenAiOutputItem item;
				do {
					if (reader.match("{output[{id")) {
						item.id = reader.string();
					} else if (reader.match("{output[{type")) {
						item.type = reader.string();
					} else if (reader.match("{output[{status")) {
						item.status = reader.string();
					} else if (reader.match("{output[{arguments")) {
						item.arguments = reader.string();
					} else if (reader.match("{output[{call_id")) {
						item.call_id = reader.string();
					} else if (reader.match("{output[{name")) {
						item.name = reader.string();
					} else if (reader.match("{output[{content[**")) {
						AiResponseEx::OpenAiOutputItem::Content content;
						reader.nest([&](){
							if (reader.match("@{type")) {
								content.type = reader.string();
							} else if (reader.match("@{text") || reader.match("@{refusal")) {
								content.text = reader.string();
							}
						});
						item.content.push_back(content);
					} else if (reader.match("{output[{finish_reason")) {
						ret.d.stop_reason = reader.string();
					}
				} while (reader.next());
				ret.d.ex.openai.output.push_back(std::move(item));
			} else if (reader.match("{stop_reason")) {
				ret.d.ex.stop_reason = reader.string();
				if (ret.d.ex.stop_reason == "end_turn") {
					ret.d.completed = true;
				} else if (ret.d.ex.stop_reason == "tool_use") {
					ret.d.completed = true;
				} else {
					ret.d.completed = false;
					ret.d.error_status = ret.d.ex.stop_reason;
				}
			} else if (reader.match("{stop_details{explanation")) {
				ret.d.error_message = reader.string();
			} else if (reader.match("{usage{input_tokens")) {
				ret.d.ex.usage.input_tokens = reader.number();
			} else if (reader.match("{usage{cache_creation_input_tokens")) {
				ret.d.ex.usage.cache_creation_input_tokens = reader.number();
			} else if (reader.match("{usage{cache_read_input_tokens")) {
				ret.d.ex.usage.cache_read_input_tokens = reader.number();
			} else if (reader.match("{usage{cache_creation{ephemeral_5m_input_tokens")) {
				ret.d.ex.usage.cache_creation.ephemeral_5m_input_tokens = reader.number();
			} else if (reader.match("{usage{cache_creation{ephemeral_1h_input_tokens")) {
				ret.d.ex.usage.cache_creation.ephemeral_1h_input_tokens = reader.number();
			} else if (reader.match("{usage{output_tokens")) {
				ret.d.ex.usage.output_tokens = reader.number();
			} else if (reader.match("{usage{service_tier")) {
				ret.d.ex.usage.service_tier = reader.string();
			} else if (reader.match("{usage{inference_geo")) {
				ret.d.ex.usage.inference_geo = reader.string();
			} else if (reader.match("{error{type")) {
				ret.d.ex.error.type = ret.d.error_status = reader.string();
				ret.d.completed = false;
			} else if (reader.match("{error{message")) {
				ret.d.ex.error.message = ret.d.error_message = reader.string();
				ret.d.completed = false;
			}
		}
		if (ret.d.ex.api_id == GenerativeAI::ProviderID::Anthropic) {
			if (!ret.d.ex.anthropic.content.empty()) {
				for (AiResponseEx::AnthropicContentItem const &item : ret.d.ex.anthropic.content) {
					if (item.type == "text") {
						ret.d.content += item.text;
					}
				}
			}
		} else if (ret.d.ex.api_id == GenerativeAI::ProviderID::OpenAI_responses) {
			if (!ret.d.ex.openai.output.empty()) {
				for (AiResponseEx::OpenAiOutputItem const &item1 : ret.d.ex.openai.output) {
					if (item1.status == "completed") {
						for (AiResponseEx::OpenAiOutputItem::Content const &item2 : item1.content) {
							if (item2.type == "refusal") {
								ret.d.error_status = "refusal";
								ret.d.error_message += item2.text;
							} else {
								ret.d.content += item2.text;
							}
						}
					}
				}
			}
		} else if (ret.d.ex.api_id == GenerativeAI::ProviderID::Merge) {
			if (ret.d.stop_reason == "stop") {
				ret.d.completed = true;
				if (!ret.d.ex.openai.output.empty()) {
					for (AiResponseEx::OpenAiOutputItem const &item1 : ret.d.ex.openai.output) {
						for (AiResponseEx::OpenAiOutputItem::Content const &item2 : item1.content) {
							ret.d.content += item2.text;
						}
					}
				}
			}
		}
		return ret;
	}

	AiResult case_Anthropic()
	{
		AiResult ret = parse_responses(GenerativeAI::ProviderID::Anthropic);
		return ret;
	}

	/**
	 * @brief Google Gemini のレスポンスを解析する。
	 * @return 解析結果
	 */
	AiResult case_Google()
	{
		AiResult ret(model.api_compatibility());
		while (reader.next()) {
			if (reader.match("{candidates[{content{parts[{text")) {
				ret.d.content = reader.string();
				ret.d.completed = true;
			} else if (reader.match("{candidates[{content{parts[**")) {
				AiResponseEx::GoogleContentItem item;
				reader.nest([&](){
					if (reader.match("{candidates[{content{parts[{functionCall{name")) {
						item.functionCall.name = reader.string();
					} else if (reader.match("{candidates[{content{parts[{functionCall{id")) {
						item.functionCall.id = reader.string();
					} else if (reader.match("{candidates[{content{parts[{text")) {
						item.functionCall.text = reader.string();
						ret.d.content += item.functionCall.text; // 累積して content に追加
					}
				});
				ret.d.ex.google.content_parts.push_back(item);
			} else if (reader.match_end_array("{candidates[{content{parts")) {
				std::string_view array_json = reader.extract(); // extract the entire array as JSON string
				if (!ret.d.ex.google.content_parts.empty()) {
					ret.d.ex.google.content_parts.back().functionCall.content_json = array_json;
				}
			} else if (reader.match("{candidates[{finishReason")) {
				ret.d.ex.stop_reason = reader.string();
				if (ret.d.ex.stop_reason == "STOP") {
					ret.d.completed = true;
				}
			} else if (reader.match("{error{message")) {
				ret.d.error_message = reader.string();
				ret.d.completed = false;
			} else if (reader.match("{error{status")) {
				ret.d.error_status = reader.string();
				ret.d.completed = false;
			} else if (reader.match("{promptFeedback{blockReason")) {
				ret.d.error_message = reader.string();
				ret.d.completed = false;
			}
		}
		return ret;
	}

	/// xAI：OpenAI Chat Completions 互換形式
	AiResult case_XAI()
	{
		return parse_openai_chat_completions_format();
	}

	/// PFN：OpenAI Chat Completions 互換形式
	AiResult case_PFN()
	{
		return parse_openai_chat_completions_format();
	}

	AiResult case_MoonshotAI()
	{
		switch (model.api_compatibility()) {
		case GenerativeAI::ProviderID::Anthropic:
			return case_Anthropic();
		default:
			return parse_openai_chat_completions_format();
		}
	}

	/// Sakura：OpenAI Chat Completions 互換形式
	AiResult case_Sakura()
	{
		return parse_openai_chat_completions_format();
	}

	AiResult case_Cloudflare()
	{
		AiResult ret(model.api_compatibility());
		while (reader.next()) {
			if (reader.match("{result{id")) {
				ret.d.ex.id = reader.string();
			} else if (reader.match("{result{model")) {
				ret.d.ex.model = reader.string();
			} else if (reader.match("{result{object")) {
				if (reader.string() == "chat.completion") {
					ret.d.completed = true;
				}
			} else if (reader.match("{result{choices[**")) {
				reader.nest();
				AiResponseEx::OpenAiChoice choice;
				do {
					if (reader.match("{result{choices[{message{content")) {
						ret.d.content = reader.string();
					} else if (reader.match("{result{choices[{index")) {
						choice.index = reader.number();
					} else if (reader.match("{result{choices[{message{role")) {
						choice.message.role = reader.string();
					} else if (reader.match("{result{choices[{message{content")) {
						choice.message.content = reader.string();
					} else if (reader.match("{result{choices[{message{tool_calls[**")) {
						reader.nest();
						AiResponseEx::OpenAiChoice::Message::ToolCall toolcall;
						do {
							if (reader.match("{result{choices[{message{tool_calls[{id")) {
								toolcall.id = reader.string();
							} else if (reader.match("{result{choices[{message{tool_calls[{type")) {
								toolcall.type = reader.string();
							} else if (reader.match("{result{choices[{message{tool_calls[{function{name")) {
								toolcall.function.name = reader.string();
							} else if (reader.match("{result{choices[{message{tool_calls[{function{arguments")) {
								toolcall.function.arguments = reader.string();
							}
						} while (reader.next());
						choice.message.tool_calls.push_back(std::move(toolcall));
					} else if (reader.match("{result{choices[{finish_reason")) {
						choice.finish_reason = reader.string();
					}
				} while (reader.next());
				ret.d.ex.openai.choices.push_back(std::move(choice));
			} else if (reader.match("{result{choices[{message{content")) {
				ret.d.content = reader.string();
			} else if (reader.match("{result{error{type")) {
				ret.d.error_status = reader.string();
				ret.d.completed = false;
			} else if (reader.match("{result{error{message")) {
				ret.d.error_message = reader.string();
				ret.d.completed = false;
			}
		}
		return ret;
	}

	AiResult case_DeepSeek()
	{
		return case_Custom();
	}

	AiResult case_OpenRouter()
	{
		return case_Custom();
	}

	AiResult case_OrcaRouter()
	{
		return case_Custom();
	}

	AiResult case_Requesty()
	{
		return case_Custom();
	}

	AiResult case_Merge()
	{
		return case_Custom();
	}

	AiResult case_Kilo()
	{
		return case_Custom();
	}

	/**
	 * @brief Ollama のレスポンスを解析する。
	 *
	 * Ollama は独自フォーマットで、生成テキストが "response" キーに入る。
	 * @return 解析結果
	 */
	AiResult case_Ollama()
	{
		AiResult ret(model.api_compatibility());
		while (reader.next()) {
			if (reader.match("{model")) {
				reader.string(); // モデル名は使用しないが読み捨てる
			} else if (reader.match("{response")) {
				ret.d.content = reader.string();
				ret.d.completed = true;
			} else if (reader.match("{error{type")) {
				ret.d.error_status = reader.string();
				ret.d.completed = false;
			} else if (reader.match("{error{message")) {
				ret.d.error_message = reader.string();
				ret.d.completed = false;
			}
		}
		return ret;
	}

	/// LM Studio：OpenAI Chat Completions 互換形式
	AiResult case_LMStudio()
	{
		return parse_openai_chat_completions_format();
	}

	/// llama.cpp：OpenAI Chat Completions 互換形式
	AiResult case_LLAMACPP()
	{
		return case_Custom();
	}
};

/**
 * @brief AIプロバイダーごとのリクエストJSONを生成するビジタークラス。
 *
 * プロバイダー名とプロンプトを受け取り、各APIが要求するJSON形式に組み立てる。
 */
struct _PromptJsonGenerator : public GenerativeAI::AbstractVisitor<std::string> {
	constexpr static float temperature_ = 0.2f; ///< 応答のランダム性（Anthropic以外で使用）
	std::string system_role;
	GenerativeAI::Model const &model;
	std::string prompt;
	std::string prefill_;// = R"-("{"messages":[")-";
	bool add_stream_false = false;
	_PromptJsonGenerator(GenerativeAI::Model const &model, std::string const &prompt)
		: model(model)
		, prompt(prompt)
	{}

	void set_prefill(std::string const &prefill)
	{
		prefill_ = prefill;
	}

	std::string modelname() const
	{
		return model.request_model_name();
	}

	std::string _generic_provider()
	{
		switch (model.api_compatibility()) {
		case GenerativeAI::ProviderID::Anthropic:
			return case_Anthropic();
		case GenerativeAI::ProviderID::OpenAI_responses:
			return case_OpenAI_responses();
		case GenerativeAI::ProviderID::Google:
			return case_Google();
		default:
			return case_OpenAI_chat_completions();
		}
	}

	/// 未知プロバイダー：空文字列を返す
	std::string case_Custom()
	{
		return {};
	}

	/**
	 * @brief OpenAI Responses API 向けのリクエストJSONを生成する。
	 * @return リクエストJSON文字列
	 */
	std::string case_OpenAI_responses()
	{
		jstream::Writer w;
		w.object({}, [&](){
			w.string("model", modelname());
			if (0) {
				w.number("temperature", temperature_); // deprecated
			}
			char const *reasoning_effort = model.reasoning_effort();
			if (reasoning_effort) {
				w.object("reasoning", [&](){
					w.string("effort", reasoning_effort);
				});
			}
			constexpr int format = 0;
			switch (format) {
			case 0:
				w.string("input", prompt);
				break;
			case 1:
				w.array("input", [&](){
					w.object({}, [&](){
						w.string("role", "user");
						w.string("content", prompt);
					});
					if (!prefill_.empty()) {
						w.object({}, [&](){
							w.string("role", "assistant");
							w.string("content", R"-("{"messages":[")-");
						});
					}
				});
				break;
			}
		});
		return w;
	}

	/**
	 * @brief OpenAI Chat Completions API 向けのリクエストJSONを生成する。
	 * @return リクエストJSON文字列
	 */
	std::string case_OpenAI_chat_completions()
	{
		jstream::Writer w;
		w.object({}, [&](){
			w.string("model", modelname());
			if (model.provider_id() == GenerativeAI::ProviderID::MoonshotAI) {
				// pass
			} else {
				w.number("temperature", temperature_);
			}
			w.array("messages", [&](){
				if (!system_role.empty()) {
					w.object({}, [&](){
						w.string("role", "system");
						w.string("content", system_role);
					});
				}
				w.object({}, [&](){
					w.string("role", "user");
					w.string("content", prompt);
				});
				if (!prefill_.empty()) {
					w.object({}, [&](){
						w.string("role", "assistant");
						w.string("content", R"-("{"messages":[")-");
					});
				}
			});
			if (add_stream_false) {
				w.boolean("stream", false);
			}
		});
		return w;
	}

	/**
	 * @brief Anthropic Claude 向けのリクエストJSONを生成する。
	 *
	 * Claude Opus 4.7（2026-04-16リリース）以降、temperature / top_p / top_k は
	 * 非推奨となりデフォルト以外の値を送ると HTTP 400 が返るため省略する。
	 * @return リクエストJSON文字列
	 */
	std::string case_Anthropic()
	{
		jstream::Writer w;
		w.object({}, [&](){
			w.string("model", modelname());
			w.array("messages", [&](){
				w.object({}, [&](){
					w.string("role", "user");
					w.string("content", prompt);
				});
				if (0) { // Claude Opus 4.6 以降で 400 Bad Request になるためコメントアウト
					if (!prefill_.empty()) {
						w.object({}, [&](){
							w.string("role", "assistant");
							w.string("content", R"-("{"messages":[")-");
						});
					}
				}
			});
			w.number("max_tokens", 1000);
			if (0) {
				// As of Claude Opus 4.7 (released 2026-04-16), temperature / top_p / top_k are deprecated.
				// Sending non-default values returns HTTP 400; omit these parameters entirely.
				// Control output via prompting or the effort parameter (low/medium/high/xhigh/max).
				// Ref: https://platform.claude.com/docs/en/about-claude/models/whats-new-claude-4-7
				w.number("temperature", temperature_);
			}
		});
		return w;
	}

	/**
	 * @brief Google Gemini 向けのリクエストJSONを生成する。
	 *
	 * Gemini API はモデル名をURLパラメータで指定するため、JSONに含まない。
	 * @return リクエストJSON文字列
	 */
	std::string case_Google()
	{
		jstream::Writer w;
		w.object({}, [&](){
			w.array("contents", [&](){
				w.object({}, [&](){
					w.array("parts", [&](){
						w.object({}, [&](){
							w.string("text", prompt);
						});
					});
				});
			});
		});
		return w;
	}

	/// xAI：OpenAI Chat Completions 互換形式
	std::string case_XAI()
	{
		return case_OpenAI_chat_completions();
	}

	/// PFN：OpenAI Chat Completions 互換形式
	std::string case_PFN()
	{
		return case_OpenAI_chat_completions();
	}

	/// Kimi
	std::string case_MoonshotAI()
	{
		switch (model.api_compatibility()) {
		case GenerativeAI::ProviderID::Anthropic:
			return case_Anthropic();
		case GenerativeAI::ProviderID::OpenAI_responses:
			return case_OpenAI_responses();
		default:
			return case_OpenAI_chat_completions();
		}
	}

	/// Sakura：OpenAI Chat Completions 互換形式
	std::string case_Sakura()
	{
		return case_OpenAI_chat_completions();
	}

	/**
	 * @brief DeepSeek 向けのリクエストJSONを生成する。
	 *
	 * streamingを無効化している点がOpenAI互換形式と異なる。
	 * @return リクエストJSON文字列
	 */
	std::string case_DeepSeek()
	{
		add_stream_false = true; // OpenAI Chat Completions 形式のJSONに "stream": false を追加する
		return case_OpenAI_chat_completions();
	}

	/**
	 * @brief Ollama 向けのリクエストJSONを生成する。
	 *
	 * Ollama は独自フォーマットで prompt キーにプロンプトを渡す。
	 * @return リクエストJSON文字列
	 */
	std::string case_Ollama()
	{
		jstream::Writer w;
		w.object({}, [&](){
			w.string("model", modelname());
			w.string("prompt", prompt);
			w.boolean("stream", false);
		});
		return w;
	}

	std::string case_Cloudflare()
	{
		jstream::Writer w;
		w.object({}, [&](){
			w.string("model", modelname());
			w.object("input", [&](){
				w.array("messages", [&](){
					w.object({}, [&](){
						w.string("role", "user");
						w.string("content", prompt);
					});
				});
			});
			if (0) {
				w.number("max_tokens", 1000);
			}
		});
		return w;
	}

	std::string case_OpenRouter()
	{
		return case_OpenAI_chat_completions();
	}

	std::string case_OrcaRouter()
	{
		return case_OpenAI_chat_completions();
	}

	std::string case_Requesty()
	{
		return case_OpenAI_chat_completions();
	}

	std::string case_Merge()
	{
		// return case_OpenAI_responses();
		jstream::Writer w;
		w.object({}, [&](){
			w.array("input", [&](){
				w.object({}, [&](){
					w.string("type", "message");
					w.string("role", "user");
					w.string("content", prompt);
				});
			});
			w.boolean("stream", false);

		});
		return w;
	}

	std::string case_Kilo()
	{
		return case_OpenAI_chat_completions();
	}

	/// LM Studio：Ollama 互換形式
	std::string case_LMStudio()
	{
		return case_Ollama();
	}

	/// llama.cpp：OpenAI Chat Completions 互換形式
	std::string case_LLAMACPP()
	{
		switch (model.api_compatibility()) {
		case GenerativeAI::ProviderID::Anthropic:
			return case_Anthropic();
		default:
			return case_OpenAI_chat_completions();
		}
	}
};

/**
 * @brief プロンプトをプロバイダー固有のAPIリクエストJSON形式に変換する。
 * @param model 使用するAIモデル情報
 * @param prompt 送信するプロンプト文字列
 * @return APIリクエスト用JSON文字列
 */
std::string AiApiBridge::generate_prompt_json(GenerativeAI::Model const &model, std::string const &prompt, std::string const &system_role, std::string const &prefill)
{
	_PromptJsonGenerator generator(model, prompt);
	generator.system_role = system_role;
	generator.set_prefill(prefill);
	return generator.visit(model.api_compatibility());
}

/**
 * @brief 現在設定されているAIモデルを返す。
 * @return AIモデル情報
 */
GenerativeAI::Model AiApiBridge::model() const
{
	return m->ai_model;
}

/**
 * @brief 使用するAIモデルを設定する。
 * @param model AIモデル情報
 */
void AiApiBridge::set_ai_model(GenerativeAI::Model model, GenerativeAI::Credential cred)
{
	m->ai_model = model;
	m->ai_credential = cred;
}

void AiApiBridge::set_timeout_seconds(int seconds)
{
	m->timeout_seconds = GenerativeAI::valid_timeout_seconds(seconds) ? seconds : GenerativeAI::default_timeout_seconds;
}

void AiApiBridge::set_cancellation_token(std::shared_ptr<std::atomic_bool> token)
{
	m->cancelled = std::move(token);
}

void AiApiBridge::set_system_role(const std::string &role)
{
	m->system_role = role;
}

AiResult AiApiBridge::open()
{
	// constexpr GenerativeAI::EndPoint::Type eptype = GenerativeAI::EndPoint::Type::Chat;

	// if (model().provider_id() == GenerativeAI::ProviderID::Unknown) {
	// 	return Error("error", "AI model is not defined.");
	// }

	m->http_ = global_inet_client();

	return {model().api_compatibility()};
}

void AiApiBridge::close()
{
	m->http_.reset();
}

AbstractInetClient *AiApiBridge::http()
{
	AbstractInetClient *ret = m->http_.get();
	assert(ret);
	return ret;
}

static GenerativeAI::EndpointError prepare_web_request(InetClient::Request &web_request,
		GenerativeAI::EndPoint::Type type, const GenerativeAI::Model &model, const GenerativeAI::Credential &credential,
		const std::string &cursor = {})
{
	const auto request = GenerativeAI::make_request(model.provider_id(), model, credential);
	const auto location = request.request_url(type, model, credential, cursor);
	if (location.error != GenerativeAI::EndpointError::None) return location.error;
	web_request.set_location(location.url);
	for (const auto &header : request.header) web_request.add_header(header);
	return GenerativeAI::EndpointError::None;
}

static AiResult endpoint_error_result(GenerativeAI::EndpointError error)
{
	using GenerativeAI::EndpointError;
	const char *message = QT_TRANSLATE_NOOP("AiApiBridge", "Check the AI endpoint URL in the model settings.");
	switch (error) {
	case EndpointError::MissingUrl:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Enter an AI endpoint URL in the model settings.");
		break;
	case EndpointError::InvalidScheme:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Use an HTTP or HTTPS endpoint URL.");
		break;
	case EndpointError::MissingHost:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Enter a host in the AI endpoint URL.");
		break;
	case EndpointError::InvalidHost:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Enter a valid endpoint host. Put IPv6 addresses in square brackets.");
		break;
	case EndpointError::InvalidPort:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Use a port from 1 to 65535, or omit the port from the endpoint URL.");
		break;
	case EndpointError::UserInfo:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Remove the username or password from the URL and use the model's credential settings.");
		break;
	case EndpointError::InvalidUrl:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Check the endpoint URL for invalid characters or percent escapes.");
		break;
	case EndpointError::InvalidCloudflareTemplate:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Use an HTTPS Cloudflare endpoint with {{ACCOUNT}} in the account path segment.");
		break;
	case EndpointError::MissingCloudflareCredential:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Enter a Cloudflare account ID and API token.");
		break;
	case EndpointError::InvalidCloudflareAccount:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Enter a 32-digit hexadecimal Cloudflare account ID.");
		break;
	case EndpointError::MissingGoogleModel:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Enter a Gemini model ID.");
		break;
	case EndpointError::UnsupportedCloudflareModelList:
		message = QT_TRANSLATE_NOOP("AiApiBridge", "Enter a model ID. This Cloudflare URL template does not support model listing.");
		break;
	case EndpointError::None:
		break;
	}

	auto result = AiResult::Error(QCoreApplication::translate("AiApiBridge", "AI configuration error").toStdString(),
	                              QCoreApplication::translate("AiApiBridge", message).toStdString());
	result.d.endpoint_error = error;
	return result;
}

#ifndef APP_GUITAR
// experimental query for multi-turn conversation with tool use support
AiResult AiApiBridge::x_request(const Query2Request &req)
{
	if (!req) return {model().api_compatibility()};

	std::string request_json;
	if (req.type == Query2Request::TEXT) {
		request_json = generate_prompt_json(model(), req.prompt_text, m->system_role);
	} else if (req.type == Query2Request::JSON) {
		request_json = req.prompt_json;
	} else {
		return {model().api_compatibility()};
	}



	int ret = -1;
	AiHttp transport(m->cancelled);
	{
		InetClient::Request web_req;
		{
			// APIキーなどの認証情報を取得してリクエストヘッダーを組み立てる

			// auto cred = get_ai_credential(model());
			auto cred = m->ai_credential;
			const auto error = prepare_web_request(web_req, GenerativeAI::EndPoint::Type::Chat, model(), cred);
			if (error != GenerativeAI::EndpointError::None) return endpoint_error_result(error);
		}
		{
			InetClient::Post post;
			post.content_type = "application/json";
			post.data.insert(post.data.end(), request_json.begin(), request_json.end());
			ret = transport.post(web_req, &post);
		}
	}

	std::string response_json;
	if (ret >= 0) {
		char const *data = transport.content_data();
		size_t size = transport.content_length();
		response_json.assign(data, size);

		// fprintf(stderr, "%s\n", response_json.c_str());
	}
	if (response_json.empty()) {
		logprintf(LOG_DEFAULT, "No response received from AI API.\n");
		return {model().api_compatibility()};
	}

	AiResult result = AiChatResponseParser(model(), response_json).visit(model().api_compatibility());
	return result;
}
#endif

/**
 * @brief 指定されたエンドポイントタイプに対してプロンプトを送信し、AIの応答を取得する。
 *
 * @param eptype エンドポイントの種類（例: Chat, Modelsなど）
 * @param prompt 送信するプロンプト文字列
 * @param req 追加のリクエスト情報（将来的な拡張用）
 * @return AIからの応答を含むAiResultオブジェクト
 */
AiResult AiApiBridge::request(GenerativeAI::EndPoint::Type eptype, std::string const &prompt, Query2Request const &req, std::string const &prefill)
{
	std::string response_json;
	{
		std::string request_json;
		if (eptype == GenerativeAI::EndPoint::Type::Chat) {
			request_json = generate_prompt_json(model(), prompt, m->system_role, prefill);

		}

		InetClient::Request web_req;
		{
			// APIキーなどの認証情報を取得してリクエストヘッダーを組み立てる
			// GenerativeAI::Credential cred = global_get_ai_credential(model());
			GenerativeAI::Credential cred = m->ai_credential;

#ifdef APP_GUITAR
			{ // experimental: 1Password support
				if (misc::starts_with(cred.api_key, "op://")) {
					bool ok = false;
					std::string errmsg;
					if (global->onepassword) {
						QString account_name;
						QString secret_path = QString::fromStdString(cred.api_key.substr(5));
						int at = secret_path.indexOf('@');
						if (at >= 0) {
							account_name = secret_path.left(at);
							secret_path = "op://" + secret_path.mid(at + 1);
							QString key = global->onepassword->getapikey(account_name, secret_path);
							if (!key.isEmpty()) {
								cred.api_key = key.toStdString();
								ok = true;
							} else {
								errmsg = "Failed to retrieve API key from 1Password. Please check your 1Password configuration.";
							}
						} else {
							errmsg = "Invalid 1Password API key format. Expected 'op://account_name/secret_path'.";
						}
					} else {
						errmsg  = "1Password integration is not available. Cannot retrieve API key.";
					}
					if (!ok) {
						// QMessageBox::critical(nullptr, "AI API Key Retrieval Error", errmsg);
						logprintf(LOG_DEFAULT, "API Key Retrieval Error: %s\n", errmsg.c_str());
						return AiResult::Error("API Key Retrieval Error", errmsg);
					}
				}
			}
#endif

			const auto error = prepare_web_request(web_req, eptype, model(), cred, req.cursor);
			if (error != GenerativeAI::EndpointError::None) return endpoint_error_result(error);
		}
		
		{
			const int timeout_ms = m->timeout_seconds * 1000;
			const bool chat = eptype == GenerativeAI::EndPoint::Type::Chat;
			InetClient::Post post;
			if (chat) {
				post.content_type = "application/json";
				post.data.assign(request_json.begin(), request_json.end());
			} else if (eptype != GenerativeAI::EndPoint::Type::Models) {
				return Error("Error", "Invalid request type");
			}

#if USE_AI_HTTP
			AiHttp http(m->cancelled, timeout_ms);
			const int ret = chat ? http.post(web_req, &post) : http.get(web_req);
#else
			WebContext webcx;
			const QUrl url(QString::fromStdString(web_req.url().full_request()), QUrl::StrictMode);
			if (!ai_proxy::configure(webcx, url)) {
				auto result = Error(QCoreApplication::translate("AiApiBridge", "AI transport error").toStdString(),
				                    AiHttp::tr("Invalid proxy settings.").toStdString());
				result.d.transport_error = GenerativeAI::TransportError::InvalidProxy;
				return result;
			}
			WebClient http(&webcx);
			WebClient::RequestOption options;
			options.keep_alive = false;
			options.timeout_ms = timeout_ms;
			options.cancelled = m->cancelled ? m->cancelled : std::make_shared<std::atomic_bool>(false);
			options.max_response_size = GenerativeAI::max_response_bytes;
			const int ret = web_request(http, web_req, chat ? &post : nullptr, options);
#endif
			if (ret < 0) {
#if USE_AI_HTTP
				const auto kind = http.error();
				const auto message = http.error_message();
#else
				const auto [kind, message] = web_error(http.error(), timeout_ms);
#endif
				auto result = Error(QCoreApplication::translate("AiApiBridge", "AI transport error").toStdString(),
				                    message.toStdString());
				result.d.transport_error = kind;
				return result;
			}
#if !USE_AI_HTTP
			// Do not expose a plain HTTP proxy's error page in diagnostics.
			if (ret / 100 == 2 || url.scheme() == "https" || !webcx.http_proxy() || webcx.http_proxy()->socks5())
#endif
			{
				response_json.assign(http.content_data(), http.content_length());
			}

			std::string_view httpstat = http_status_text(ret);


			if (ret < 200 || ret >= 300) {
				std::string msg = std::to_string(ret);
				msg += '\n';
				msg += httpstat;

				std::string error_message;
				{
					jstream::Reader reader;
					reader.parse(response_json, [&](){
						if (reader.match("{error{message")) {
							error_message = reader.string();
						}
						return true;
					});
				}
				if (!error_message.empty()) {
					msg += '\n';
					msg += error_message;
				}

				AiResult r = AiResult::Error("Error", msg);
				r.d.content = response_json;
				return r;
			}
		}
	}


	if (eptype == GenerativeAI::EndPoint::Type::Chat) {
		return AiChatResponseParser(model(), response_json).visit(model().provider_id());
	}

	if (eptype == GenerativeAI::EndPoint::Type::Models) {
		AiResult ret{model().api_compatibility()};
		ret.d.completed = true;
		ret.d.content = response_json;
		return ret;
	}

	return {model().api_compatibility()};
}

AiResult AiApiBridge::request(std::string const &prompt, std::string const &prefill)
{
	AiApiBridge::Query2Request req;
	return request(GenerativeAI::EndPoint::Type::Chat, prompt, req, prefill);
}

enum class ModelListFormat { OpenAI, Ollama, Gemini };

static AiResult::Model read_list_model(jstream::Reader &reader, ModelListFormat format)
{
	AiResult::Model model;
	std::string fallback_id;
	std::string fallback_owner;
	std::string fallback_created;
	bool has_created = false;
	const auto model_depth = reader.depth();
	reader.nest([&] {
		if (reader.depth() != model_depth) return;
		const auto key = reader.key();
		if (format == ModelListFormat::OpenAI && key == "created" && reader.state() == jstream::Key) {
			has_created = true;
			model.created.clear();
		}
		if (!reader.is_constant()) return;
		const auto value = reader.isstring() ? reader.string() : std::string{};
		if (format == ModelListFormat::Gemini) {
			if (key == "name") model.id = value;
		} else if (format == ModelListFormat::Ollama) {
			if (key == "model") model.id = value;
			if (key == "name") fallback_id = value;
			if (key == "modified_at") model.created = value;
		} else {
			if (key == "id") model.id = value;
			if (key == "model") fallback_id = value;
			if (key == "object") model.object = value;
			if (key == "created") model.created = reader.isnull() ? std::string{} : reader.string();
			if (key == "created_at") fallback_created = reader.isnull() ? std::string{} : reader.string();
			if (key == "owned_by") model.owned_by = value;
			if (key == "provider") fallback_owner = value;
		}
	});

	constexpr std::string_view prefix = "models/";
	if (format == ModelListFormat::Gemini && model.id.starts_with(prefix)) model.id.erase(0, prefix.size());
	if (model.id.empty()) model.id = std::move(fallback_id);
	if (model.owned_by.empty()) model.owned_by = std::move(fallback_owner);
	if (!has_created && format == ModelListFormat::OpenAI) model.created = std::move(fallback_created);
	return model;
}

static bool read_model_page(std::string_view json, ModelListFormat format, AiResult::Models &models, std::string &cursor)
{
	jstream::Reader reader(json.data(), json.data() + json.size());
	
	if (!reader.next() || !reader.is_start_object()) return false;

	const bool gemini = format == ModelListFormat::Gemini;
	const std::string_view list_key = format == ModelListFormat::OpenAI ? "data" : "models";
	bool found_list = false;
	bool in_list = false;
	bool has_more = false;
	cursor.clear();

	while (reader.next() && reader.depth() != 0) {
		if (in_list && reader.depth() == 3 && reader.is_start_object()) {
			auto model = read_list_model(reader, format);
			if (!reader.is_end_object() || reader.depth() != 2) return false;
			if (!model.id.empty()) models.list.push_back(std::move(model));
			continue;
		}
		if (reader.depth() != 1) continue;
		if (reader.is_end_array()) in_list = false;
		if (reader.state() != jstream::Key) continue;

		const auto key = reader.key();
		if (!reader.next() || !(reader.is_constant() || reader.is_start_array() || reader.is_start_object())) return false;
		if (key == list_key) {
			if (!reader.is_start_array()) return false;
			found_list = in_list = true;
		} else if (key == "error" && reader.is_start_object()) {
			return false;
		} else if (gemini && key == "nextPageToken") {
			if (!reader.isstring()) return false;
			cursor = reader.string();
		} else if (format == ModelListFormat::OpenAI) {
			if (key == "has_more") has_more = reader.istrue();
			if (key == "next_cursor") cursor = reader.isstring() ? reader.string() : std::string{};
		}
	}

	if (reader.has_error() || !reader.is_end_object() || reader.depth() != 0 || in_list) return false;
	const auto tail = reader.extract(reader.tell(), reinterpret_cast<uintptr_t>(json.data() + json.size()));
	if (tail.find_first_not_of(" \t\r\n") != std::string_view::npos) return false;
	if (!gemini && !has_more) cursor.clear();
	// The Gemini REST response may omit an empty models array.
	return found_list || gemini;
}

std::optional<AiResult::Models> AiApiBridge::queryModels(std::string *configuration_error)
{
	if (configuration_error) configuration_error->clear();

	using GenerativeAI::ProviderID;
	const auto query_model = model();
	const auto cancelled = m->cancelled;
	AiApiBridge bridge;
	bridge.set_ai_model(query_model, m->ai_credential);
	bridge.set_cancellation_token(cancelled);
	bridge.set_timeout_seconds(m->timeout_seconds);

	const auto provider = query_model.provider_id();
	const bool ollama = provider == ProviderID::Ollama;
	const bool local_openai = provider == ProviderID::LMStudio || provider == ProviderID::LLAMACPP;
	const bool gemini = !ollama && !local_openai && query_model.api_compatibility() == ProviderID::Google;
	const auto format = gemini ? ModelListFormat::Gemini : ollama ? ModelListFormat::Ollama : ModelListFormat::OpenAI;
	AiResult::Models models;
	// Page tokens are opaque. A repeated token means continuation cannot make progress.
	std::set<std::string> requested_tokens;

	AiApiBridge::Query2Request req{GenerativeAI::EndPoint::Type::Models};
	do {
		if (cancelled && cancelled->load()) return std::nullopt;
		const auto result = bridge.request(GenerativeAI::EndPoint::Type::Models, {}, req, {});
		if (!result) {
			if (configuration_error && (result.d.endpoint_error != GenerativeAI::EndpointError::None ||
			                            result.d.transport_error != GenerativeAI::TransportError::None)) {
				*configuration_error = result.error_message();
			}
			return std::nullopt;
		}

		if (!read_model_page(result.d.content, format, models, req.cursor)) return std::nullopt;
		if (!req.cursor.empty() && !requested_tokens.insert(req.cursor).second) return std::nullopt;
	} while (!req.cursor.empty());

	if (cancelled && cancelled->load()) return std::nullopt;
	return models;
}

// GenerativeAI::Credential AiApiBridge::default_credential(GenerativeAI::Model model)
// {
// 	return global_get_ai_credential(model);
// }


