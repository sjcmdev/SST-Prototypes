#include "Core/dspch.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

#include "Core/Input/KeyBinding.hpp"

namespace SST
{
	static std::string trimCopy(std::string_view value)
	{
		const std::size_t first = value.find_first_not_of(" \t\r\n");
		if (first == std::string_view::npos)
			return {};
		const std::size_t last = value.find_last_not_of(" \t\r\n");
		return std::string(value.substr(first, last - first + 1));
	}

	static std::string toLowerCopy(std::string_view value)
	{
		std::string result(value);
		std::transform(result.begin(), result.end(), result.begin(), [](unsigned char ch) {
			return static_cast<char>(std::tolower(ch));
		});
		return result;
	}

	std::optional<KeyChord> ParseKeyChord(std::string_view text)
	{
		// A sequence separator is a comma that is not the key itself ("Ctrl+," is one chord; ToString writes "Comma").
		std::size_t comma=std::string_view::npos;
		for(std::size_t i=1;i<text.size();++i)if(text[i]==','&&text[i-1]!='+'){comma=i;break;}
		if (comma!=std::string_view::npos && comma+1<text.size()) {
			auto first=ParseKeyChord(text.substr(0,comma)),second=ParseKeyChord(text.substr(comma+1));
			if(!first || !second || first->secondKey!=KeyCode::Unknown || second->secondKey!=KeyCode::Unknown)return std::nullopt;
			first->secondKey=second->key;first->secondModifiers=second->modifiers;return first;
		}
		std::string input = trimCopy(text);
		if (input.empty())
			return std::nullopt;

		KeyModifiers modifiers = KeyModifiers::None;
		KeyCode key = KeyCode::Unknown;
		std::size_t start = 0;
		while (start <= input.size())
		{
			const std::size_t end = input.find('+', start);
			const std::string token = trimCopy(std::string_view(input).substr(start, end == std::string::npos ? input.size() - start : end - start));
			if (!token.empty())
			{
				const std::string lower = toLowerCopy(token);
				if (lower == "ctrl" || lower == "control")
					modifiers = modifiers | KeyModifiers::Ctrl;
				else if (lower == "shift")
					modifiers = modifiers | KeyModifiers::Shift;
				else if (lower == "alt")
					modifiers = modifiers | KeyModifiers::Alt;
				else if (lower == "super" || lower == "cmd" || lower == "command" || lower == "meta")
					modifiers = modifiers | KeyModifiers::Super;
				else
				{
					auto parsedKey = ParseKeyCode(token);
					if (!parsedKey)
						return std::nullopt;
					if (key != KeyCode::Unknown)
						return std::nullopt;
					key = *parsedKey;
				}
			}

		if (end == std::string::npos)
			break;
			start = end + 1;
		}

		if (key == KeyCode::Unknown)
			return std::nullopt;

		return KeyChord{key, modifiers};
	}
} // namespace SST
