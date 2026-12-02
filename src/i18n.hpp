#pragma once

#include <string>

namespace pme {

enum class Language { English, Russian };
Language language();
void set_language(Language value);
Language read_language();
void save_language(Language value);
const char* tr(const char* english);
std::string count_label(long long value, const char* one, const char* other,
                        const char* russian_one, const char* russian_few, const char* russian_many);

} // namespace pme
