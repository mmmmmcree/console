#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include <cstddef>
#include <functional>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lcf::console::details {

class LineEditor
{
public:
    using completion_callback_t = std::function<std::string(std::string_view)>;
public:
    static StorageRequirements storage_requirements(std::size_t max_input_bytes, std::size_t history_capacity) noexcept;
public:
    LineEditor(std::pmr::memory_resource * resource_p, std::size_t max_input_bytes, std::size_t history_capacity);
public:
    void feedText(std::string_view utf8_text) noexcept;
    void setText(std::string_view utf8_text) noexcept;
    void clear() noexcept;
    void pushHistory(std::string_view line) noexcept;
    std::optional<std::string> feedKey(EditKey key, const completion_callback_t & completer) noexcept;

    std::size_t getHistoryCount() const noexcept { return m_history_count; }
    InputStateView getStateView() const noexcept;
    std::string copyText() const;
private:
    void setBuffer(std::string_view text) noexcept;
    std::string_view historyAt(std::size_t index) const noexcept;
    std::size_t prevUtf8Index(std::size_t pos) const noexcept;
    std::size_t nextUtf8Index(std::size_t pos) const noexcept;
private:
    struct HistoryEntry
    {
        std::size_t m_offset = 0;
        std::size_t m_length = 0;
    };

    std::size_t m_max_input_bytes = 0;
    std::pmr::string m_input;
    std::pmr::string m_draft;
    std::size_t m_cursor = 0;
    std::pmr::vector<char> m_history_storage;
    std::pmr::vector<HistoryEntry> m_history_entries;
    std::size_t m_history_head = 0;
    std::size_t m_history_count = 0;
    std::size_t m_history_write_pos = 0;
    std::optional<std::size_t> m_history_cursor {};
};

} // namespace lcf::console::details
