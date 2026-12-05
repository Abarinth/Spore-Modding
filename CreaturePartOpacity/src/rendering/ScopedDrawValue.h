#pragma once

// Nested draws can change these values
// Restore the previous value when the draw finishes or returns early

template<class T>
class ScopedDrawValue
{
public:
    // Capture a value even when the caller will decide what to assign inside the scope
    explicit ScopedDrawValue(T& slot) : slot(slot), previous(slot) {}

    ScopedDrawValue(T& slot, T value) : ScopedDrawValue(slot)
    {
        slot = value;
    }

    ScopedDrawValue(const ScopedDrawValue&) = delete;
    ScopedDrawValue& operator=(const ScopedDrawValue&) = delete;

    ~ScopedDrawValue()
    {
        slot = previous;
    }

private:
    T& slot;
    T previous;
};
