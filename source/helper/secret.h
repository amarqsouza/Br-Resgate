#pragma once

#include <QByteArray>

namespace Resgate
{
// A password or key, in memory that never goes to the swap nor to a crash file, and
// that is erased at the end (specs.md, seção 5.4). Move-only.
class Secret
{
public:
    Secret() = default;
    // Erases the original too.
    explicit Secret(QByteArray &text);
    Secret(Secret &&other) noexcept;
    Secret &operator=(Secret &&other) noexcept;
    ~Secret();

    bool isEmpty() const
    {
        return m_size == 0;
    }
    // To give to a program. Whoever receives it calls erase() after using it.
    QByteArray copy() const;
    static void erase(QByteArray &text);

private:
    void clear();

    char *m_memory = nullptr;
    qsizetype m_size = 0;
    qsizetype m_reserved = 0;
};
}
