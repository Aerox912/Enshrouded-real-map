#pragma once

#include <windows.h>

#include <cstddef>
#include <new>

namespace HdMapLod {

// Vulkan dispatchable handles are not wrapped. Routes retain the next dispatch
// function for each exact handle and are retired when that handle is destroyed.
template <typename Handle, typename Function>
class RouteTable final {
public:
    struct Reservation {
        Reservation* next{};
        Handle handle{};
        Function function{};
        void* context{}; // Non-owning; follows the instance/device lifetime.
    };

    RouteTable() = default;
    RouteTable(const RouteTable&) = delete;
    RouteTable& operator=(const RouteTable&) = delete;

    ~RouteTable() {
        auto* current = head_;
        while (current != nullptr) {
            auto* next = current->next;
            delete current;
            current = next;
        }
    }

    Reservation* Reserve() const noexcept {
        return new (std::nothrow) Reservation{};
    }

    bool Insert(Reservation* reservation, Handle handle, Function function) noexcept {
        if (reservation == nullptr || handle == nullptr || function == nullptr) return false;
        AcquireSRWLockExclusive(&lock_);
        for (auto* current = head_; current != nullptr; current = current->next) {
            if (current->handle == handle) {
                ReleaseSRWLockExclusive(&lock_);
                return false;
            }
        }
        reservation->handle = handle;
        reservation->function = function;
        reservation->next = head_;
        head_ = reservation;
        ReleaseSRWLockExclusive(&lock_);
        return true;
    }

    Function Find(Handle handle) const noexcept {
        if (handle == nullptr) return nullptr;
        AcquireSRWLockShared(&lock_);
        Function result = nullptr;
        for (auto* current = head_; current != nullptr; current = current->next) {
            if (current->handle == handle) {
                result = current->function;
                break;
            }
        }
        ReleaseSRWLockShared(&lock_);
        return result;
    }

    bool SetContext(Handle handle, void* context) noexcept {
        AcquireSRWLockExclusive(&lock_);
        for (auto* current = head_; current != nullptr; current = current->next) {
            if (current->handle == handle) {
                current->context = context;
                ReleaseSRWLockExclusive(&lock_); return true;
            }
        }
        ReleaseSRWLockExclusive(&lock_); return false;
    }

    void* FindContext(Handle handle) const noexcept {
        AcquireSRWLockShared(&lock_);
        void* context = nullptr;
        for (auto* current = head_; current != nullptr; current = current->next) {
            if (current->handle == handle) { context = current->context; break; }
        }
        ReleaseSRWLockShared(&lock_); return context;
    }

    Function Remove(Handle handle) noexcept {
        if (handle == nullptr) return nullptr;
        AcquireSRWLockExclusive(&lock_);
        auto** cursor = &head_;
        while (*cursor != nullptr && (*cursor)->handle != handle) {
            cursor = &(*cursor)->next;
        }
        auto* removed = *cursor;
        if (removed != nullptr) *cursor = removed->next;
        ReleaseSRWLockExclusive(&lock_);
        if (removed == nullptr) return nullptr;
        const auto function = removed->function;
        delete removed;
        return function;
    }

    std::size_t RemoveByValue(Function value) noexcept {
        if (value == nullptr) return 0;
        AcquireSRWLockExclusive(&lock_);
        std::size_t removedCount = 0;
        auto** cursor = &head_;
        while (*cursor != nullptr) {
            auto* current = *cursor;
            if (current->function == value) {
                *cursor = current->next;
                delete current;
                ++removedCount;
            } else {
                cursor = &current->next;
            }
        }
        ReleaseSRWLockExclusive(&lock_);
        return removedCount;
    }

private:
    mutable SRWLOCK lock_ = SRWLOCK_INIT;
    Reservation* head_{};
};

}  // namespace HdMapLod
