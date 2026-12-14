#include "Core/dspch.hpp"

#include "Core/Input/ContextManager.hpp"

#include <algorithm>

namespace SST
{
	void ContextManager::SetActive(std::string context, bool active)
	{
		auto it = std::find(m_ActiveContexts.begin(), m_ActiveContexts.end(), context);
		if (active)
		{
			if (it == m_ActiveContexts.end())
			{
				m_ActiveContexts.push_back(std::move(context));
				++m_Revision;
			}
			return;
		}

		if (it != m_ActiveContexts.end())
		{
			m_ActiveContexts.erase(it);
			++m_Revision;
		}
	}

	void ContextManager::Clear()
	{
		if (!m_ActiveContexts.empty())
			++m_Revision;
		m_ActiveContexts.clear();
	}

	bool ContextManager::IsActive(const std::string &context) const
	{
		return std::find(m_ActiveContexts.begin(), m_ActiveContexts.end(), context) != m_ActiveContexts.end();
	}
} // namespace SST
