#include "Core/dspch.hpp"

#include "Core/Input/KeyChord.hpp"
#include "Core/Input/KeyBinding.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <sstream>

namespace SST
{
	namespace
	{
		// One table for ToString (first name) and ParseKeyCode (every name, case-insensitive), so a saved chord always reads back.
		// The aliases are the ImGui key names the Settings recorder passes (LeftArrow, Keypad0, GraveAccent ...).
		struct KeyName
		{
			KeyCode code;
			std::array<const char *, 3> names;
		};
		constexpr KeyName keyNames[] = {
			{KeyCode::Space, {"Space"}},
			{KeyCode::Apostrophe, {"Apostrophe", "'"}},
			{KeyCode::Comma, {"Comma", ","}},
			{KeyCode::Minus, {"Minus", "-"}},
			{KeyCode::Period, {"Period", ".", "Dot"}},
			{KeyCode::Slash, {"Slash", "/"}},
			{KeyCode::Semicolon, {"Semicolon", ";"}},
			{KeyCode::Equal, {"Equal", "=", "Plus"}},
			{KeyCode::LeftBracket, {"LeftBracket", "["}},
			{KeyCode::Backslash, {"Backslash", "\\"}},
			{KeyCode::RightBracket, {"RightBracket", "]"}},
			{KeyCode::GraveAccent, {"`", "GraveAccent", "Grave"}},
			{KeyCode::Escape, {"Esc", "Escape"}},
			{KeyCode::Enter, {"Enter", "Return"}},
			{KeyCode::Tab, {"Tab"}},
			{KeyCode::Backspace, {"Backspace"}},
			{KeyCode::Insert, {"Insert"}},
			{KeyCode::Delete, {"Delete", "Del"}},
			{KeyCode::Right, {"Right", "RightArrow"}},
			{KeyCode::Left, {"Left", "LeftArrow"}},
			{KeyCode::Down, {"Down", "DownArrow"}},
			{KeyCode::Up, {"Up", "UpArrow"}},
			{KeyCode::PageUp, {"PageUp"}},
			{KeyCode::PageDown, {"PageDown"}},
			{KeyCode::Home, {"Home"}},
			{KeyCode::End, {"End"}},
			{KeyCode::CapsLock, {"CapsLock"}},
			{KeyCode::ScrollLock, {"ScrollLock"}},
			{KeyCode::NumLock, {"NumLock"}},
			{KeyCode::PrintScreen, {"PrintScreen"}},
			{KeyCode::Pause, {"Pause"}},
			{KeyCode::KeypadDecimal, {"KeypadDecimal"}},
			{KeyCode::KeypadDivide, {"KeypadDivide"}},
			{KeyCode::KeypadMultiply, {"KeypadMultiply"}},
			{KeyCode::KeypadSubtract, {"KeypadSubtract"}},
			{KeyCode::KeypadAdd, {"KeypadAdd"}},
			{KeyCode::KeypadEnter, {"KeypadEnter"}},
			{KeyCode::KeypadEqual, {"KeypadEqual"}},
			{KeyCode::Menu, {"Menu"}},
		};

		bool equalsIgnoreCase(std::string_view a, std::string_view b)
		{
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
				return std::tolower(x) == std::tolower(y);
			});
		}

		std::optional<int> numberAfter(std::string_view token, std::string_view prefix)
		{
			if (token.size() <= prefix.size() || !equalsIgnoreCase(token.substr(0, prefix.size()), prefix))
				return std::nullopt;
			const auto digits = token.substr(prefix.size());
			if (!std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return std::isdigit(c) != 0; }) || digits.size() > 3)
				return std::nullopt;
			return std::stoi(std::string(digits));
		}
	} // namespace

	std::string ToString(KeyCode key)
	{
		const auto native = static_cast<int>(key);
		if ((key >= KeyCode::A && key <= KeyCode::Z) || (key >= KeyCode::D0 && key <= KeyCode::D9))
			return std::string(1, static_cast<char>(native));
		if (key >= KeyCode::F1 && key <= KeyCode::F12)
			return "F" + std::to_string(native - static_cast<int>(KeyCode::F1) + 1);
		if (key >= KeyCode::Keypad0 && key <= KeyCode::Keypad9)
			return "Keypad" + std::to_string(native - static_cast<int>(KeyCode::Keypad0));
		for (const KeyName &entry : keyNames)
			if (entry.code == key)
				return entry.names[0];
		return "Key" + std::to_string(native);
	}

	std::optional<KeyCode> ParseKeyCode(std::string_view token)
	{
		if (token.size() == 1 && std::isalpha(static_cast<unsigned char>(token[0])))
			return static_cast<KeyCode>(static_cast<int>(KeyCode::A) + (std::toupper(static_cast<unsigned char>(token[0])) - 'A'));
		if (token.size() == 1 && std::isdigit(static_cast<unsigned char>(token[0])))
			return static_cast<KeyCode>(static_cast<int>(KeyCode::D0) + (token[0] - '0'));
		for (const KeyName &entry : keyNames)
			for (const char *name : entry.names)
				if (name && equalsIgnoreCase(token, name))
					return entry.code;
		if (const auto fn = numberAfter(token, "F"); fn && *fn >= 1 && *fn <= 12)
			return static_cast<KeyCode>(static_cast<int>(KeyCode::F1) + (*fn - 1));
		if (const auto pad = numberAfter(token, "Keypad"); pad && *pad <= 9)
			return static_cast<KeyCode>(static_cast<int>(KeyCode::Keypad0) + *pad);
		if (const auto raw = numberAfter(token, "Key"); raw && *raw > 0)
			return static_cast<KeyCode>(*raw);
		return std::nullopt;
	}

	std::string ToString(const KeyChord &chord)
	{
		if(chord.secondKey!=KeyCode::Unknown)return ToString(KeyChord{chord.key,chord.modifiers})+", "+ToString(KeyChord{chord.secondKey,chord.secondModifiers});
		std::ostringstream out;
		if (HasModifier(chord.modifiers, KeyModifiers::Ctrl))
			out << "Ctrl+";
		if (HasModifier(chord.modifiers, KeyModifiers::Shift))
			out << "Shift+";
		if (HasModifier(chord.modifiers, KeyModifiers::Alt))
			out << "Alt+";
		if (HasModifier(chord.modifiers, KeyModifiers::Super))
			out << "Super+";
		out << ToString(chord.key);
		return out.str();
	}
} // namespace SST
