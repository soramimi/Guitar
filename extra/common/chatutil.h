#ifndef CHATUTIL_H
#define CHATUTIL_H

#include <ai/GenerativeAI.h>
#include <string>

bool get_model_conf(std::string const &config_file_path, std::string const &secret_config_dir, GenerativeAI::ModelConf *ai_modelconf);

GenerativeAI::Credential get_ai_credential(GenerativeAI::ModelConf const &model);

std::vector<std::string_view> split_lines(std::string_view const &str);


#endif // CHATUTIL_H
