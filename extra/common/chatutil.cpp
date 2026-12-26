
#include "chatutil.h"
#include <QSettings>
#include <QString>
#include <joinpath.h>

bool get_model_conf(std::string const &config_file_path, std::string const &secret_config_dir, GenerativeAI::ModelConf *ai_modelconf)
{
	std::string path = secret_config_dir / "aimodels.json";
	std::optional<std::vector<GenerativeAI::ModelConf>> opt = GenerativeAI::ModelConf::load(nullptr, path.c_str());
	if (opt) {
		QString guid;
		{
			QSettings s(QString::fromStdString(config_file_path), QSettings::IniFormat);
			s.beginGroup("AI");
			guid = s.value("DefaultModelGUID").toString();
			s.endGroup();
		}
		for (GenerativeAI::ModelConf const &mc : *opt) {
			if (mc.guid == guid) {
				*ai_modelconf = mc;
				return true;
			}
		}
	}
	return false;
}

// AiApiBridgeからコールバックされる関数
GenerativeAI::Credential get_ai_credential(const GenerativeAI::ModelConf &model)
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


std::vector<std::string_view> split_lines(const std::string_view &str)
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
