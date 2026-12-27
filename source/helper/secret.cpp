#include "secret.h"

#include <cstring>
#include <sys/mman.h>
#include <utility>

namespace Resgate
{
Secret::Secret(QByteArray &text)
{
    constexpr qsizetype Page = 4096;
    if (!text.isEmpty()) {
        const qsizetype reserved = (text.size() + Page - 1) / Page * Page;
        void *memory = ::mmap(nullptr, size_t(reserved), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (memory != MAP_FAILED) {
            ::mlock(memory, size_t(reserved));
            ::madvise(memory, size_t(reserved), MADV_DONTDUMP);
            m_memory = static_cast<char *>(memory);
            m_reserved = reserved;
            m_size = text.size();
            std::memcpy(m_memory, text.constData(), size_t(m_size));
        }
    }
    erase(text);
}

Secret::Secret(Secret &&other) noexcept
    : m_memory(std::exchange(other.m_memory, nullptr))
    , m_size(std::exchange(other.m_size, 0))
    , m_reserved(std::exchange(other.m_reserved, 0))
{
}

Secret &Secret::operator=(Secret &&other) noexcept
{
    if (this != &other) {
        clear();
        m_memory = std::exchange(other.m_memory, nullptr);
        m_size = std::exchange(other.m_size, 0);
        m_reserved = std::exchange(other.m_reserved, 0);
    }
    return *this;
}

Secret::~Secret()
{
    clear();
}

QByteArray Secret::copy() const
{
    return m_memory ? QByteArray(m_memory, m_size) : QByteArray();
}

void Secret::erase(QByteArray &text)
{
    if (!text.isEmpty()) {
        ::explicit_bzero(text.data(), size_t(text.size()));
    }
    text.clear();
}

void Secret::clear()
{
    if (m_memory) {
        ::explicit_bzero(m_memory, size_t(m_reserved));
        ::munmap(m_memory, size_t(m_reserved));
    }
    m_memory = nullptr;
    m_size = 0;
    m_reserved = 0;
}
}
