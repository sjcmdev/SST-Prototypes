#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace SST
{
	class ContextManager
	{
	public:
		void SetActive(std::string context, bool active = true);
		void Clear();

		[[nodiscard]] bool IsActive(const std::string &context) const;
		// Bumped only when the active set really changes; a pending key sequence is dropped when it moves.
		[[nodiscard]] std::uint64_t Revision() const noexcept { return m_Revision; }

	private:
		std::vector<std::string> m_ActiveContexts;
		std::uint64_t m_Revision = 0;
	};
} // namespace SST
