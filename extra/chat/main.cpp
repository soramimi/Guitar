
// chat: Simple Chat
//
// experimental code for generating commit messages using AI

#include "../common/ConfigParser.h"
#include "../common/selectitem.h"
#include "ai/AiApiBridge.h"
#include "FileTypeDetector.h"
#include "common/fmt.h"
#include "common/joinpath.h"
#include "common/q/FileInfo.h"
#include "common/str.h"
#include <inet/curlclient.h>
#include <inet/webclient.h>
#include "ApplicationSettings.h"
#include "common/jstream.h"

#include <QCoreApplication>
#include <QSettings>

#ifdef _WIN32
#include "common/wstring.h"
#include <ProcessWin.h>
#include <shlobj.h>
#include <string>
#include <windows.h>
#else
#include <BasicProcessPosix.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#define O_BINARY 0
#endif

namespace misc {

std::string realpath(const char *path);
std::string realpath(std::string const &path);

}

static CurlContext curlcx;
static GenerativeAI::ModelConf ai_modelconf;

struct Option {
	std::string secret_config_dir;
	std::string config_file_path;
	std::string prompt;
	int timeout_seconds = GenerativeAI::default_timeout_seconds;
};

Option opt;

GenerativeAI::Credential get_ai_credential(GenerativeAI::ModelConf const &model)
{
	GenerativeAI::Credential cred;
	std::string env_name = model.api_key_symbol;
	if (!env_name.empty()) {
		char const *env = std::getenv(env_name.c_str());
		if (env) {
			cred.api_key = env;
		} else {
			// fprintf(stderr, "Warning: Environment variable %s is not set. API key for %s will be empty.\n", env_name.c_str(), model.model_name().c_str());
		}
	}
	return cred;
}

std::shared_ptr<AbstractInetClient> global_inet_client()
{
	std::shared_ptr<AbstractInetClient> http;
	http = std::make_shared<CurlClient>(&curlcx);
	return http;
}

//

FileTypeDetector file_type_detector;

std::string global_mimetype_by_file(std::string const &path)
{
	return file_type_detector.detect_by_file(path.c_str()).mimetype.toStdString();
}

struct GitReturn {
	int exit_code = -1;
	std::string out_text;
	operator bool() const
	{
		return exit_code == 0;
	}
	operator std::string() const
	{
		return out_text;
	}
};

static std::string quoted_text(std::string const &str)
{
	std::string out = "\"";
	for (char c : str) {
		if (c == '\"') { // triple quotes
			out += "\"\"\"";
		} else {
			out += c;
		}
	}
	out += "\"";
	return out;
}

static std::vector<std::string_view> split_lines(std::string_view const &str)
{
	std::vector<std::string_view> ret;
	char const *begin = str.data();
	char const *end = begin + str.size();
	char const *ptr = begin;
	char const *left = ptr;
	while (1) {
		int c = 0;
		if (ptr < end) {
			c = (unsigned char)*ptr;
		}
		if (c == '\n' || c == '\r' || c == 0) {
			char const *right = ptr;
			if (c == '\n') {
				ptr++;
			} else if (c == '\r') {
				ptr++;
				if (ptr < end && *ptr == '\n') {
					ptr++;
				}
			}
			ret.emplace_back(left, right - left);
			if (c == 0) break;
			left = ptr;
		} else {
			ptr++;
		}
	}
	return ret;
}

AiResult request(Option const &opt)
{
	AiApiBridge api;
	GenerativeAI::Credential cred = get_ai_credential(ai_modelconf);
	ai_modelconf.model.api_compatibility_override = GenerativeAI::parse_api_type(ai_modelconf.api_type);
	api.set_ai_model(ai_modelconf.model, cred);
	api.set_timeout_seconds(opt.timeout_seconds);
	
	return api.request(opt.prompt, {});
}

#ifdef _WIN32
bool getline(char **line, size_t *len, FILE *stream)
{
	if (!line || !len || !stream) {
		return false;
	}
	std::string str;
	int c;
	while ((c = fgetc(stream)) != EOF) {
		str += (char)c;
		if (c == '\n') {
			break;
		}
	}
	if (str.empty() && c == EOF) {
		return false;
	}
	size_t new_len = str.size() + 1;
	if (*line == nullptr || *len < new_len) {
		char *new_line = (char *)realloc(*line, new_len);
		if (!new_line) {
			return false;
		}
		*line = new_line;
		*len = new_len;
	}
	memcpy(*line, str.c_str(), new_len);
	return true;
}
#endif

int main2(int argc, char **argv)
{
	bool f_stdin = false;
	std::string_view f_file;

	int argi = 1;
	while (argi < argc) {
		if (*argv[argi] == '-') {
			std::string_view arg(argv[argi++]);
			if (arg == "-f") {
				if (argi < argc) {
					f_file = argv[argi++];
				} else {
					fprintf(stderr, "Option -f requires an argument\n");
					return 1;
				}
			} else if (arg == "--timeout") {
				const int seconds = argi < argc ? QString::fromLocal8Bit(argv[argi++]).toInt() : 0;
				if (!GenerativeAI::valid_timeout_seconds(seconds)) {
					fprintf(stderr, "--timeout requires 1 to %d seconds\n", GenerativeAI::max_timeout_seconds);
					return 1;
				}
				opt.timeout_seconds = seconds;
			} else if (arg == "--stdin") {
				f_stdin = true;
			} else {
				fprintf(stderr, "Unknown option: %s\n", argv[argi]);
				return 1;
			}
		} else {
			if (!opt.prompt.empty()) {
				opt.prompt += ' ';
			}
			opt.prompt += argv[argi];
			argi++;
		}
	}
	
	if (!f_file.empty()) {
		int fd = open(std::string(f_file).c_str(), O_RDONLY | O_BINARY);
		if (fd != -1) {
			struct stat st;
			if (fstat(fd, &st) == 0) {
				std::string content(st.st_size, '\0');
				if (read(fd, content.data(), st.st_size) == st.st_size) {
					opt.prompt += content;
				}
			}
			close(fd);			
		}
	} else if (opt.prompt.empty()) {
		if (f_stdin) {
			while (1) {
				char *line = nullptr;
				size_t len = 0;
				if (getline(&line, &len, stdin) == -1) break;
				std::string_view sv(line, std::strlen(line));
				opt.prompt += sv;
				free(line);
			}
		}
	}

	if (opt.prompt.empty()) {
		fprintf(stderr, "Usage: %s [--timeout seconds] [-f file | --stdin] <prompt>\n", argv[0]);
		return 1;
	}

	{
		std::string path = opt.secret_config_dir / "aimodels.json";
		auto models = GenerativeAI::ModelConf::load(nullptr, path.c_str());
		if (models) {
			QString guid;
			{
				QSettings s(QString::fromStdString(opt.config_file_path), QSettings::IniFormat);
				s.beginGroup("AI");
				guid = s.value("DefaultModelGUID").toString();
				s.endGroup();
			}
			for (GenerativeAI::ModelConf const &mc : *models) {
				if (mc.guid == guid) {
					ai_modelconf = mc;
					break;
				}
			}
		}
	}
	
	// ai_model.reasoning_effort_ = "low";

	const auto msg = request(opt);
	if (!msg) {
		fprintf(stderr, "Error generating message: %s - %s\n", msg.error_status().c_str(), msg.error_message().c_str());
		return 1;
	}
	if (!msg.d.content.empty()) puts(msg.d.content.c_str());

	return 0;
}

int main3jev(int argc, char **argv)
{
	GenerativeAI::Credential cred;
	{
		QSettings s("/home/soramimi/.config/soramimi.jp/.secret/jev.ini", QSettings::IniFormat);
		cred.api_key = s.value("TYPESAFE_API_KEY").toString().toStdString();
	}
	
	GenerativeAI::Request req;
	req.header.push_back("Authorization: Bearer " + cred.api_key);
	
	req.endpoint.url_ = "https://api.typesafe.ai/v1";
	req.endpoint.suffix_ = "/systemone";
	req.model_name = "jev-latest";
	constexpr std::string_view obfuscation_key = "obfuscation key qwerty123";

	std::string request;
	
	struct Noul {
		std::string state;
		struct Question {
			std::string name;
			std::string instructions;
			std::string criteria_true;
			std::string criteria_false;
		};
		std::vector<Question> questions;
	};
	
	Noul noul;
	noul.state = "About the Earth.";
	Noul::Question q;
	q.name = "new_noul_1";
	q.instructions = "Is the Earth a sphere?";
	q.criteria_true = "Sphere.";
	q.criteria_false = "Flat.";
	noul.questions.push_back(q);

	{
		jstream::Writer w;
		w.object({}, [&](){
			w.string("state", noul.state);
			w.string("model", "jev-latest");
			w.object("questions", [&](){
				for (size_t i = 0; i < noul.questions.size(); ++i) {
					Noul::Question const &q = noul.questions[i];
					w.object(q.name, [&](){
						w.string("type", "noul");
						w.string("instructions", q.instructions);
						w.object("criteria", [&](){
							w.string("true", q.criteria_true);
							w.string("false", q.criteria_false);
						});
					});
				}
			});
		});
		request = w;
	}
	
	InetClient::Request web_req;
	{
		web_req.set_location(req.endpoint.url(GenerativeAI::EndPoint::Type::Chat, {}, cred, {}));
		for (std::string const &h : req.header) {
			web_req.add_header(h);
		}
	}
	
	{
		std::shared_ptr<AbstractInetClient> http = global_inet_client();
		
		int ret = -1;
		{
			InetClient::Post post;
			post.content_type = "application/json";
			post.data.insert(post.data.end(), request.begin(), request.end());
			ret = http->post(web_req, &post);
		}
		size_t size = http->content_length();
		char const *data = http->content_data();
		
		puts(request.c_str());
		
		std::string response(data, size);
		puts(response.c_str());
		
		double noul = 0.0;
		jstream::Reader r(data, size);
		while (r.next()) {
			if (r.match("{answers{new_noul_1{noul")) {
				noul = r.number();
			}
		}
		printf("--- %f\n", noul);
	}
	
	return 0;
}

#ifdef _WIN32
static std::string writable_generic_config_location()
{
	PWSTR path = nullptr;

	HRESULT hr = SHGetKnownFolderPath(
		FOLDERID_LocalAppData, // %LOCALAPPDATA%
		KF_FLAG_DEFAULT,
		nullptr,
		&path);

	if (FAILED(hr)) {
		return { };
	}

	std::string result = misc::convert_wstr_to_str(path);
	CoTaskMemFree(path);

	return result;
}
#else
static std::string writable_generic_config_location()
{
	return misc::realpath("~/.config");
}
#endif

int main(int argc, char **argv)
{
	WebClient::initialize();
	QCoreApplication a(argc, argv); // QNetworkAccessManager を利用するために必要
	
	if (0) {
		return { };
	}

	std::string organization_name = "soramimi.jp";
	std::string application_name = "chat";
	std::string generic_config_dir = writable_generic_config_location();
	std::string app_org_config_dir = generic_config_dir / organization_name;
	std::string app_config_dir = generic_config_dir / organization_name / application_name;
	std::string app_secret_config_dir = app_org_config_dir / ".secret";
	opt.secret_config_dir = app_secret_config_dir;
	opt.config_file_path = app_config_dir / application_name + ".ini";
	opt.config_file_path = misc::realpath(opt.config_file_path);

	return main2(argc, argv);
	// return main3jev(argc, argv);
}
