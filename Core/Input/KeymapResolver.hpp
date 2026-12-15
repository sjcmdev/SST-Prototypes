#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "Core/Diagnostics/StructuredError.hpp"
#include "Core/Input/ContextExpr.hpp"
#include "Core/Input/KeyChord.hpp"
#include "Core/Types/CoreIds.hpp"

namespace SST
{
	enum class KeymapLayer : std::uint8_t
	{
		Global = 0,
		Project = 1,
		WindowLocal = 2
	};

	struct KeyBinding
	{
		std::string id;
		KeyChord chord;
		CommandID commandId;
		ContextExpr when;
		KeymapLayer layer = KeymapLayer::Global;
		bool enabled = true;
		// Fires while a text field has keyboard focus (Save, Close ...). Chords without Ctrl/Alt never do; Ctrl+Z/Y stay the field's (kbvs2).
		bool allowInText = false;
	};

	struct KeyBindingConflict
	{
		KeyBinding existingBinding;
		KeyBinding newBinding;
	};

	struct RegisteredBinding
	{
		KeyBinding binding;
		std::size_t order = 0;
	};

	class ContextManager;

	// What the first chord of a key press means in the active contexts: a full binding or the start of a sequence.
	enum class KeyMatch : std::uint8_t
	{
		None = 0,
		Binding = 1,
		Prefix = 2
	};

	// Defaults come from RegisterBinding (apps, any time during startup); user bindings from the keybindings file or
	// Settings. A user binding replaces the default with the same id whatever the order, so a late app registration
	// never undoes a user's choice. Only user bindings are saved.
	class KeymapResolver
	{
	public:
		[[nodiscard]] Result<void> RegisterBinding(KeyBinding binding);
		// User binding from Settings: rejected when it conflicts with another active binding.
		[[nodiscard]] Result<void> ReplaceBinding(KeyBinding binding);
		// User bindings from the keybindings file, applied together; conflicts are reported, not rejected.
		void SetUserBindings(std::vector<KeyBinding> bindings);
		void ResetBinding(const std::string &id);
		void ResetAll();
		[[nodiscard]] std::vector<KeyBinding> UserBindings() const;
		[[nodiscard]] bool IsUserBinding(const std::string &id) const;
		[[nodiscard]] bool HasDefault(const std::string &id) const;
		void Clear();

		[[nodiscard]] std::optional<KeyBinding> Resolve(const KeyChord &chord, const ContextManager &contextManager, bool textInput = false) const;
		// Higher layer wins, then a binding with a matching `when` over a global one, then the later registration.
		[[nodiscard]] KeyMatch Classify(const KeyChord &firstChord, const ContextManager &contextManager, bool textInput = false) const;
		[[nodiscard]] bool IsPrefix(const KeyChord &chord, const ContextManager &contextManager) const;
		[[nodiscard]] std::vector<KeyBinding> ListBindings() const;
		[[nodiscard]] std::vector<KeyBinding> GetAllBindings() const;
		[[nodiscard]] const std::vector<KeyBindingConflict> &GetConflicts() const noexcept;

	private:
		void addEffective(KeyBinding binding, bool log = true);
		void rebuild(bool log = true);
		[[nodiscard]] const KeyBinding *findDefault(const std::string &id) const;

		std::vector<KeyBinding> m_Defaults;
		std::vector<KeyBinding> m_UserBindings;
		std::vector<RegisteredBinding> m_Bindings;
		std::vector<KeyBindingConflict> m_Conflicts;
		std::size_t m_NextOrder = 1;
	};
} // namespace SST
