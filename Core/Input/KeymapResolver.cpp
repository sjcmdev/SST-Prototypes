#include "Core/dspch.hpp"

#include "Core/Input/KeymapResolver.hpp"

#include "Core/Input/ContextManager.hpp"
#include "Core/Logging/Logger.hpp"

namespace SST
{
	[[nodiscard]] static int layerPriority(KeymapLayer layer)
	{
		return static_cast<int>(layer);
	}

	[[nodiscard]] static StructuredError makeKeymapError(
		std::string code,
		std::string userMessage,
		std::string technicalDetails,
		std::string suggestion)
	{
		return StructuredError{
			ErrorCategory::Validation,
			Severity::Error,
			std::move(userMessage),
			std::move(technicalDetails),
			std::move(suggestion),
			"KeymapResolver",
			std::move(code)};
	}

	Result<void> KeymapResolver::RegisterBinding(KeyBinding binding)
	{
		if (binding.id.empty())
		{
			return makeKeymapError(
				"keymap.register.empty_id",
				"Key binding registration failed.",
				"Binding id is empty.",
				"Provide a stable binding id for diagnostics and conflict reports.");
		}

		if (!binding.commandId)
		{
			return makeKeymapError(
				"keymap.register.empty_command",
				"Key binding registration failed.",
				"Binding '" + binding.id + "' has an empty command id.",
				"Bind shortcuts only to registered command ids.");
		}

		if (binding.chord.key == KeyCode::Unknown)
		{
			return makeKeymapError(
				"keymap.register.empty_key",
				"Key binding registration failed.",
				"Binding '" + binding.id + "' has an unknown key.",
				"Normalize platform input before registering bindings.");
		}

		if (const auto it = std::find_if(m_Defaults.begin(), m_Defaults.end(), [&](const KeyBinding &d) { return d.id == binding.id; }); it != m_Defaults.end())
		{
			*it = std::move(binding);   // re-registration of the same id replaces, never duplicates
			rebuild();
			return {};
		}
		m_Defaults.push_back(binding);
		const auto user = std::find_if(m_UserBindings.begin(), m_UserBindings.end(), [&](const KeyBinding &u) { return u.id == binding.id; });
		if (user == m_UserBindings.end())
		{
			addEffective(std::move(binding));
			return {};
		}
		rebuild();   // the user binding was placed as an extra; it now takes the default's slot
		return {};
	}

	[[nodiscard]] static bool sameFirstChord(const KeyChord &a, const KeyChord &b)
	{
		return a.key == b.key && a.modifiers == b.modifiers;
	}

	[[nodiscard]] static bool contextsOverlap(const KeyBinding &a, const KeyBinding &b)
	{
		// ponytail: `when` is a free expression; empty (global) or identical text is treated as overlapping, other pairs as
		// disjoint. Parse ContextExpr into atoms if apps start combining contexts with && / ||.
		return a.when.Empty() || b.when.Empty() || a.when.GetExpression() == b.when.GetExpression();
	}

	void KeymapResolver::addEffective(KeyBinding binding, bool log)
	{
		const bool single = binding.chord.secondKey == KeyCode::Unknown;
		for (const RegisteredBinding &registered : m_Bindings)
		{
			const KeyBinding &existing = registered.binding;
			if (!existing.enabled || !binding.enabled || !sameFirstChord(existing.chord, binding.chord) || !contextsOverlap(existing, binding))
				continue;
			const bool existingSingle = existing.chord.secondKey == KeyCode::Unknown;
			const bool singleVsPrefix = single != existingSingle;
			// Equal chords on different layers are an intended override; a single key that is also a prefix never is.
			if (singleVsPrefix || (existing.layer == binding.layer && existing.chord == binding.chord))
			{
				m_Conflicts.push_back({existing, binding});
				if (log)
					DS_LOG_WARN("KeyBinding conflict: '{}' conflicts with '{}' on chord '{}'", binding.id, existing.id, ToString(binding.chord));
			}
		}
		m_Bindings.push_back(RegisteredBinding{std::move(binding), m_NextOrder++});
	}

	const KeyBinding *KeymapResolver::findDefault(const std::string &id) const
	{
		const auto it = std::find_if(m_Defaults.begin(), m_Defaults.end(), [&](const KeyBinding &d) { return d.id == id; });
		return it == m_Defaults.end() ? nullptr : &*it;
	}

	void KeymapResolver::rebuild(bool log)
	{
		// Each conflict is logged once, when it appears: a rebuild finds the known ones again.
		const std::vector<KeyBindingConflict> previous = std::move(m_Conflicts);
		m_Bindings.clear();
		m_Conflicts.clear();
		m_NextOrder = 1;
		const auto userFor = [&](const std::string &id) {
			return std::find_if(m_UserBindings.begin(), m_UserBindings.end(), [&](const KeyBinding &u) { return u.id == id; });
		};
		for (const KeyBinding &defaultBinding : m_Defaults)
		{
			const auto user = userFor(defaultBinding.id);
			if (user == m_UserBindings.end())
			{
				addEffective(defaultBinding, false);
				continue;
			}
			KeyBinding effective = *user;
			effective.allowInText = defaultBinding.allowInText;   // a property of the command, not of the key
			addEffective(std::move(effective), false);
		}
		for (const KeyBinding &user : m_UserBindings)
			if (findDefault(user.id) == nullptr)
				addEffective(user, false);
		if (!log)
			return;
		for (const KeyBindingConflict &conflict : m_Conflicts)
			if (std::none_of(previous.begin(), previous.end(), [&](const KeyBindingConflict &p) { return p.existingBinding.id == conflict.existingBinding.id && p.newBinding.id == conflict.newBinding.id; }))
				DS_LOG_WARN("KeyBinding conflict: '{}' conflicts with '{}' on chord '{}'", conflict.newBinding.id, conflict.existingBinding.id, ToString(conflict.newBinding.chord));
	}

	void KeymapResolver::Clear()
	{
		m_Defaults.clear();
		m_UserBindings.clear();
		m_Bindings.clear();
		m_Conflicts.clear();
		m_NextOrder = 1;
	}

	Result<void> KeymapResolver::ReplaceBinding(KeyBinding binding)
	{
		if (binding.id.empty() || !binding.commandId || binding.chord.key == KeyCode::Unknown)
			return makeKeymapError("keymap.replace.invalid", "Shortcut is incomplete.", "Binding id, command or key is empty.", "Choose a key.");
		KeymapResolver candidate = *this;
		const auto id = binding.id;
		std::erase_if(candidate.m_UserBindings, [&](const KeyBinding &u) { return u.id == id; });
		candidate.m_UserBindings.push_back(std::move(binding));
		candidate.rebuild(false);   // a rejected candidate is reported to the caller, not logged
		for (const KeyBindingConflict &conflict : candidate.m_Conflicts)
			if (conflict.newBinding.id == id || conflict.existingBinding.id == id)
				return makeKeymapError("keymap.replace.conflict", "Shortcut conflicts with another binding.",
					"'" + conflict.existingBinding.id + "' and '" + conflict.newBinding.id + "' share " + ToString(conflict.newBinding.chord) + ".",
					"Choose another shortcut.");
		*this = std::move(candidate);
		return {};
	}

	void KeymapResolver::SetUserBindings(std::vector<KeyBinding> bindings)
	{
		m_UserBindings.clear();
		for (KeyBinding &binding : bindings)
		{
			if (binding.id.empty() || !binding.commandId || binding.chord.key == KeyCode::Unknown)
				continue;
			std::erase_if(m_UserBindings, [&](const KeyBinding &u) { return u.id == binding.id; });
			m_UserBindings.push_back(std::move(binding));
		}
		rebuild();
	}

	void KeymapResolver::ResetBinding(const std::string &id)
	{
		std::erase_if(m_UserBindings, [&](const KeyBinding &u) { return u.id == id; });
		rebuild();
	}

	void KeymapResolver::ResetAll()
	{
		m_UserBindings.clear();
		rebuild();
	}

	std::vector<KeyBinding> KeymapResolver::UserBindings() const
	{
		return m_UserBindings;
	}

	bool KeymapResolver::IsUserBinding(const std::string &id) const
	{
		return std::any_of(m_UserBindings.begin(), m_UserBindings.end(), [&](const KeyBinding &u) { return u.id == id; });
	}

	bool KeymapResolver::HasDefault(const std::string &id) const
	{
		return findDefault(id) != nullptr;
	}

	[[nodiscard]] static bool usable(const KeyBinding &binding, const ContextManager &contextManager, bool textInput)
	{
		return binding.enabled && (!textInput || binding.allowInText) && binding.when.Matches(contextManager);
	}

	[[nodiscard]] static bool outranks(const RegisteredBinding &a, const RegisteredBinding *b)
	{
		if (b == nullptr)
			return true;
		const auto rank = [](const RegisteredBinding &r) {
			return std::tuple{layerPriority(r.binding.layer), !r.binding.when.Empty(), r.order};
		};
		return rank(a) > rank(*b);
	}

	KeyMatch KeymapResolver::Classify(const KeyChord &firstChord, const ContextManager &contextManager, bool textInput) const
	{
		const RegisteredBinding *single = nullptr;
		const RegisteredBinding *prefix = nullptr;
		for (const RegisteredBinding &registered : m_Bindings)
		{
			const KeyBinding &binding = registered.binding;
			if (!sameFirstChord(binding.chord, firstChord) || !usable(binding, contextManager, textInput))
				continue;
			auto &slot = binding.chord.secondKey == KeyCode::Unknown ? single : prefix;
			if (outranks(registered, slot))
				slot = &registered;
		}
		if (prefix == nullptr)
			return single ? KeyMatch::Binding : KeyMatch::None;
		if (single == nullptr)
			return KeyMatch::Prefix;
		return outranks(*prefix, single) ? KeyMatch::Prefix : KeyMatch::Binding;
	}

	bool KeymapResolver::IsPrefix(const KeyChord &chord, const ContextManager &contextManager) const
	{
		return Classify(chord, contextManager) == KeyMatch::Prefix;
	}

	std::optional<KeyBinding> KeymapResolver::Resolve(const KeyChord &chord, const ContextManager &contextManager, bool textInput) const
	{
		const RegisteredBinding *best = nullptr;
		for (const RegisteredBinding &registered : m_Bindings)
			if (registered.binding.chord == chord && usable(registered.binding, contextManager, textInput) && outranks(registered, best))
				best = &registered;
		if (best == nullptr)
			return std::nullopt;
		return best->binding;
	}

	std::vector<KeyBinding> KeymapResolver::ListBindings() const
	{
		std::vector<KeyBinding> bindings;
		bindings.reserve(m_Bindings.size());
		for (const RegisteredBinding &registered : m_Bindings)
			bindings.push_back(registered.binding);
		return bindings;
	}

	std::vector<KeyBinding> KeymapResolver::GetAllBindings() const
	{
		return ListBindings();
	}

	const std::vector<KeyBindingConflict> &KeymapResolver::GetConflicts() const noexcept
	{
		return m_Conflicts;
	}
} // namespace SST
