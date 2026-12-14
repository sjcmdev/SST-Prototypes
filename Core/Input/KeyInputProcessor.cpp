#include "Core/dspch.hpp"

#include "Core/Input/KeyInputProcessor.hpp"

#include "Core/Input/ContextManager.hpp"

namespace SST
{
	KeyInputProcessor::KeyInputProcessor(KeymapResolver &resolver, ContextManager &contextManager)
		: m_Resolver(resolver), m_ContextManager(contextManager)
	{
	}

	static constexpr auto SequenceTimeout = std::chrono::seconds(2);

	std::string KeyInputProcessor::PendingHint(Clock::time_point now) const
	{
		if(m_Prefix && now>=m_Deadline)m_Prefix.reset();
		if(m_Prefix)return ToString(*m_Prefix)+" was pressed. Waiting for second key…";
		return now<m_MessageDeadline?m_Message:"";
	}
	void KeyInputProcessor::CancelPending() const {m_Prefix.reset();}
	bool KeyInputProcessor::HasPending(Clock::time_point now) const {return m_Prefix && now<m_Deadline;}

	Result<KeyInputResult> KeyInputProcessor::HandleKeyPressed(const KeyChord &chord,bool rightAlt,bool textInput,Clock::time_point now) const
	{
		const bool ctrl=HasModifier(chord.modifiers,KeyModifiers::Ctrl),alt=HasModifier(chord.modifiers,KeyModifiers::Alt);
		// AltGr arrives as Ctrl+Alt (Polish letters): never a shortcut while typing.
		if(rightAlt || (textInput && ctrl && alt && chord.key>=KeyCode::A && chord.key<=KeyCode::Z)) {m_Prefix.reset();return KeyInputResult{};}
		if(chord.key>=KeyCode::LeftShift && chord.key<=KeyCode::RightSuper)return KeyInputResult{};
		if(m_Prefix && (now>=m_Deadline || m_ContextManager.Revision()!=m_PrefixContextRevision))m_Prefix.reset();
		if(chord.key==KeyCode::Escape && m_Prefix){m_Prefix.reset();return KeyInputResult{true,{}};}
		if(m_Prefix) {
			KeyChord sequence=*m_Prefix;sequence.secondKey=chord.key;sequence.secondModifiers=chord.modifiers;m_Prefix.reset();
			const auto binding=m_Resolver.Resolve(sequence,m_ContextManager);
			if(!binding) {   // swallowed: the second key must not leak into the focused widget
				m_Message="No shortcut "+ToString(sequence);m_MessageDeadline=now+SequenceTimeout;
				return KeyInputResult{true,{}};
			}
			return KeyInputResult{true,binding->commandId};
		}
		if(textInput && !ctrl && !alt)return KeyInputResult{};   // plain and Shift keys belong to the text field
		switch(m_Resolver.Classify(chord,m_ContextManager,textInput)) {
		case KeyMatch::Prefix:
			m_Prefix=chord;m_Deadline=now+SequenceTimeout;m_PrefixContextRevision=m_ContextManager.Revision();m_Message.clear();
			return KeyInputResult{true,{}};
		case KeyMatch::Binding:
			if(const auto binding=m_Resolver.Resolve(chord,m_ContextManager,textInput))return KeyInputResult{true,binding->commandId};
			return KeyInputResult{};
		case KeyMatch::None:
			break;
		}
		return KeyInputResult{};
	}
} // namespace SST
