#include "Core/dspch.hpp"

#include "Core/Input/KeyInputProcessor.hpp"

#include "Core/Input/ContextManager.hpp"

namespace SST
{
	KeyInputProcessor::KeyInputProcessor(KeymapResolver &resolver, ContextManager &contextManager)
		: m_Resolver(resolver), m_ContextManager(contextManager)
	{
	}

	std::string KeyInputProcessor::PendingHint(Clock::time_point now) const
	{
		if(now>=m_Deadline)m_Prefix.reset();
		return m_Prefix?ToString(*m_Prefix)+" was pressed. Waiting for second key…":"";
	}
	Result<KeyInputResult> KeyInputProcessor::HandleKeyPressed(const KeyChord &chord,bool rightAlt,bool textInput,Clock::time_point now) const
	{
		if(rightAlt || (textInput && HasModifier(chord.modifiers,KeyModifiers::Ctrl) && HasModifier(chord.modifiers,KeyModifiers::Alt) && chord.key>=KeyCode::A && chord.key<=KeyCode::Z)) {m_Prefix.reset();return KeyInputResult{};}
		if(chord.key>=KeyCode::LeftShift && chord.key<=KeyCode::RightSuper)return KeyInputResult{};
		if(now>=m_Deadline)m_Prefix.reset();
		if(chord.key==KeyCode::Escape && m_Prefix){m_Prefix.reset();return KeyInputResult{true,{}};}
		KeyChord sequence=chord;
		if(m_Prefix) {sequence=*m_Prefix;sequence.secondKey=chord.key;sequence.secondModifiers=chord.modifiers;m_Prefix.reset();}
		else if(m_Resolver.IsPrefix(chord,m_ContextManager)){m_Prefix=chord;m_Deadline=now+std::chrono::seconds(2);return KeyInputResult{true,{}};}
		std::optional<KeyBinding> binding = m_Resolver.Resolve(sequence, m_ContextManager);
		if (!binding)
			return KeyInputResult{};

		KeyInputResult inputResult;
		inputResult.handled = true;
		inputResult.commandId = binding->commandId;
		return inputResult;
	}
} // namespace SST
