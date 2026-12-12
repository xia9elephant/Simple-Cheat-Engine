#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <unordered_set>
#include <utility>
#include <vector>

class MemoryScanner {
public:
    MemoryScanner() = default;

    ~MemoryScanner() {
        close_process();
    }

    MemoryScanner(const MemoryScanner&) = delete;
    MemoryScanner& operator=(const MemoryScanner&) = delete;

    MemoryScanner(MemoryScanner&& other) noexcept
        : process_(other.process_),
          candidates_(std::move(other.candidates_)),
          has_scan_(other.has_scan_) {
        other.process_ = nullptr;
        other.has_scan_ = false;
    }

    MemoryScanner& operator=(MemoryScanner&& other) noexcept {
        if (this != &other) {
            close_process();
            process_ = other.process_;
            candidates_ = std::move(other.candidates_);
            has_scan_ = other.has_scan_;

            other.process_ = nullptr;
            other.has_scan_ = false;
        }
        return *this;
    }

    bool attach_process(DWORD pid) {
        close_process();
        candidates_.clear();
        has_scan_ = false;
        locked_ = false;

        if (pid == 0) {
            return false;
        }

        process_ = OpenProcess(
            PROCESS_QUERY_INFORMATION |
                PROCESS_VM_READ |
                PROCESS_VM_WRITE |
                PROCESS_VM_OPERATION,
            FALSE,
            pid);

        return process_ != nullptr;
    }

    void reset() noexcept {
        candidates_.clear();
        has_scan_ = false;
        locked_ = false;
    }

    bool is_locked() const noexcept {
        return locked_;
    }

    bool lock_to_candidate(size_t index) noexcept {
        if (index >= candidates_.size()) {
            return false;
        }

        const Candidate locked = candidates_[index];
        candidates_.resize(1);
        candidates_[0] = locked;
        has_scan_ = true;
        locked_ = true;
        return true;
    }

    bool first_scan(double target) noexcept {
        candidates_.clear();
        has_scan_ = false;
        locked_ = false;

        if (process_ == nullptr || !std::isfinite(target)) {
            return false;
        }

        try {
        std::unordered_set<uint64_t> seen;
        seen.reserve(65536);

        std::vector<unsigned char> buffer;
        MEMORY_BASIC_INFORMATION info{};
        ULONG_PTR address = 0;
        while (VirtualQueryEx(
            process_,
            reinterpret_cast<LPCVOID>(address),
            &info,
            sizeof(info)) == sizeof(info)) {

            if (is_readable_region(info) &&
                info.RegionSize > 0 &&
                info.RegionSize < (1ULL << 30)) {

                if (buffer.size() < info.RegionSize) {
                    buffer.resize(info.RegionSize);
                }

                SIZE_T bytes_read = 0;
                if (ReadProcessMemory(
                        process_,
                        info.BaseAddress,
                        buffer.data(),
                        info.RegionSize,
                        &bytes_read) &&
                    bytes_read == info.RegionSize) {

                    const unsigned char* data = buffer.data();
                    const ULONG_PTR base =
                        reinterpret_cast<ULONG_PTR>(info.BaseAddress);

                    const auto integer_matches = [target](double value) {
                        return value == target;
                    };
                    const auto float_matches = [target](double value) {
                        return std::fabs(value - target) < 1e-3;
                    };
                    const auto double_matches = [target](double value) {
                        return std::fabs(value - target) < 1e-6;
                    };

                    if (!scan_typed<int16_t>(
                            data, bytes_read, base, TypeId::Int16,
                            integer_matches, seen) ||
                        !scan_typed<int32_t>(
                            data, bytes_read, base, TypeId::Int32,
                            integer_matches, seen) ||
                        !scan_typed<uint32_t>(
                            data, bytes_read, base, TypeId::UInt32,
                            integer_matches, seen) ||
                        !scan_typed<float>(
                            data, bytes_read, base, TypeId::Float,
                            float_matches, seen) ||
                        !scan_typed<double>(
                            data, bytes_read, base, TypeId::Double,
                            double_matches, seen)) {
                        break;
                    }
                }
            }

            if (info.RegionSize == 0) {
                break;
            }

            const ULONG_PTR next_address =
                reinterpret_cast<ULONG_PTR>(info.BaseAddress) +
                static_cast<ULONG_PTR>(info.RegionSize);

            if (next_address <= address) {
                break;
            }
            address = next_address;
        }

        has_scan_ = true;
        return true;
        } catch (...) {
            candidates_.clear();
            has_scan_ = false;
            return false;
        }
    }

    bool refine_scan(double target) noexcept {
        if (process_ == nullptr || !has_scan_ || !std::isfinite(target)) {
            return false;
        }

        size_t kept = 0;
        for (size_t i = 0; i < candidates_.size(); ++i) {
            const Candidate& candidate = candidates_[i];
            const double current = read_value(candidate);

            if (std::isfinite(current) &&
                equals_target(current, target, candidate.type)) {
                candidates_[kept++] = candidate;
            }
        }

        candidates_.resize(kept);
        return true;
    }

    struct BatchWriteResult {
        size_t matched = 0;
        size_t succeeded = 0;
        size_t failed = 0;
        int firstSucceededIndex = -1;
    };

    bool write_value(int index, double newValue) noexcept {
        if (process_ == nullptr || index < 0 ||
            static_cast<size_t>(index) >= candidates_.size()) {
            return false;
        }

        const Candidate& candidate = candidates_[static_cast<size_t>(index)];

        unsigned char encoded[8]{};
        size_t encoded_size = 0;
        if (!encode_value(candidate.type, newValue, encoded, encoded_size)) {
            return false;
        }

        if (!write_memory(
                candidate.address,
                encoded,
                encoded_size)) {
            return false;
        }

        unsigned char readback[8]{};
        if (!read_memory(
                candidate.address,
                readback,
                encoded_size)) {
            return false;
        }

        return std::memcmp(encoded, readback, encoded_size) == 0;
    }

    // 返回顺序与内部候选顺序完全一致。
    // 读取失败的位置返回 NaN，界面上可显示为“暂时读不到”。
    BatchWriteResult write_all_equal(
        double oldValue,
        double newValue) noexcept {
        BatchWriteResult result;

        if (process_ == nullptr ||
            !std::isfinite(oldValue) ||
            !std::isfinite(newValue)) {
            return result;
        }

        for (size_t i = 0; i < candidates_.size(); ++i) {
            const Candidate& candidate = candidates_[i];
            const double current = read_value(candidate);

            if (!std::isfinite(current) ||
                !equals_target(current, oldValue, candidate.type)) {
                continue;
            }

            ++result.matched;

            if (write_value(static_cast<int>(i), newValue)) {
                if (result.firstSucceededIndex < 0) {
                    result.firstSucceededIndex =
                        static_cast<int>(i);
                }
                ++result.succeeded;
            } else {
                ++result.failed;
            }
        }

        return result;
    }

    std::vector<double> get_results(
        std::size_t maxCount =
            static_cast<std::size_t>(-1)) const noexcept {
        std::vector<double> values;

        const std::size_t count =
            maxCount < candidates_.size()
                ? maxCount
                : candidates_.size();

        try {
            values.reserve(count);

            for (std::size_t i = 0; i < count; ++i) {
                values.push_back(read_value(candidates_[i]));
            }
        } catch (...) {
            return {};
        }

        return values;
    }

private:
    enum class TypeId : uint8_t {
        Int32,
        UInt32,
        Int16,
        Float,
        Double
    };

    struct TypeInfo {
        size_t size;
        bool is_float;
    };

    struct Candidate {
        ULONG_PTR address;
        TypeId type;
    };

    static constexpr size_t kMaxResults = 300000;

    HANDLE process_ = nullptr;
    std::vector<Candidate> candidates_;
    bool has_scan_ = false;
    bool locked_ = false;

    static TypeInfo type_info(TypeId type) noexcept {
        switch (type) {
        case TypeId::Int16:
            return {2, false};
        case TypeId::Int32:
            return {4, false};
        case TypeId::UInt32:
            return {4, false};
        case TypeId::Float:
            return {4, true};
        case TypeId::Double:
            return {8, true};
        }
        return {0, false};
    }

    static uint64_t candidate_key(
        ULONG_PTR address,
        TypeId type) noexcept {
        return (static_cast<uint64_t>(address) << 8) |
               static_cast<uint64_t>(type);
    }

    static bool is_readable_region(
        const MEMORY_BASIC_INFORMATION& info) noexcept {
        if (info.State != MEM_COMMIT ||
            (info.Protect & PAGE_GUARD) != 0) {
            return false;
        }

        switch (info.Protect & 0xFF) {
        case PAGE_READONLY:
        case PAGE_READWRITE:
        case PAGE_WRITECOPY:
        case PAGE_EXECUTE_READ:
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            return true;
        default:
            return false;
        }
    }

    static double decode(
        const unsigned char* data,
        TypeId type) noexcept {
        switch (type) {
        case TypeId::Int16: {
            int16_t value;
            std::memcpy(&value, data, sizeof(value));
            return static_cast<double>(value);
        }
        case TypeId::Int32: {
            int32_t value;
            std::memcpy(&value, data, sizeof(value));
            return static_cast<double>(value);
        }
        case TypeId::UInt32: {
            uint32_t value;
            std::memcpy(&value, data, sizeof(value));
            return static_cast<double>(value);
        }
        case TypeId::Float: {
            float value;
            std::memcpy(&value, data, sizeof(value));
            return static_cast<double>(value);
        }
        case TypeId::Double: {
            double value;
            std::memcpy(&value, data, sizeof(value));
            return value;
        }
        }
        return std::numeric_limits<double>::quiet_NaN();
    }

    static bool equals_target(
        double value,
        double target,
        TypeId type) noexcept {
        if (!std::isfinite(value) || !std::isfinite(target)) {
            return false;
        }

        if (type_info(type).is_float) {
            const double tolerance =
                type == TypeId::Float ? 1e-3 : 1e-6;
            return std::fabs(value - target) < tolerance;
        }

        return value == target;
    }

    static bool encode_value(
        TypeId type,
        double value,
        unsigned char* output,
        size_t& output_size) noexcept {
        if (!std::isfinite(value)) {
            return false;
        }

        switch (type) {
        case TypeId::Int16: {
            if (value != std::trunc(value) ||
                value < static_cast<double>(std::numeric_limits<int16_t>::lowest()) ||
                value > static_cast<double>(std::numeric_limits<int16_t>::max())) {
                return false;
            }
            const int16_t converted = static_cast<int16_t>(value);
            std::memcpy(output, &converted, sizeof(converted));
            output_size = sizeof(converted);
            return true;
        }
        case TypeId::Int32: {
            if (value != std::trunc(value) ||
                value < static_cast<double>(std::numeric_limits<int32_t>::lowest()) ||
                value > static_cast<double>(std::numeric_limits<int32_t>::max())) {
                return false;
            }
            const int32_t converted = static_cast<int32_t>(value);
            std::memcpy(output, &converted, sizeof(converted));
            output_size = sizeof(converted);
            return true;
        }
        case TypeId::UInt32: {
            if (value != std::trunc(value) ||
                value < 0.0 ||
                value > static_cast<double>(std::numeric_limits<uint32_t>::max())) {
                return false;
            }
            const uint32_t converted = static_cast<uint32_t>(value);
            std::memcpy(output, &converted, sizeof(converted));
            output_size = sizeof(converted);
            return true;
        }
        case TypeId::Float: {
            const float converted = static_cast<float>(value);
            if (!std::isfinite(converted)) {
                return false;
            }
            std::memcpy(output, &converted, sizeof(converted));
            output_size = sizeof(converted);
            return true;
        }
        case TypeId::Double: {
            const double converted = value;
            std::memcpy(output, &converted, sizeof(converted));
            output_size = sizeof(converted);
            return true;
        }
        }

        return false;
    }

    bool read_memory(
        ULONG_PTR address,
        void* output,
        size_t size) const noexcept {
        if (process_ == nullptr || output == nullptr || size == 0) {
            return false;
        }

#if defined(_MSC_VER)
        __try {
            SIZE_T read_count = 0;
            return ReadProcessMemory(
                       process_,
                       reinterpret_cast<LPCVOID>(address),
                       output,
                       size,
                       &read_count) &&
                   read_count == size;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
#else
        SIZE_T read_count = 0;
        return ReadProcessMemory(
                   process_,
                   reinterpret_cast<LPCVOID>(address),
                   output,
                   size,
                   &read_count) &&
               read_count == size;
#endif
    }

    bool write_memory(
        ULONG_PTR address,
        const void* input,
        size_t size) const noexcept {
        if (process_ == nullptr || input == nullptr || size == 0) {
            return false;
        }

#if defined(_MSC_VER)
        __try {
            SIZE_T written = 0;
            return WriteProcessMemory(
                       process_,
                       reinterpret_cast<LPVOID>(address),
                       input,
                       size,
                       &written) &&
                   written == size;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
#else
        SIZE_T written = 0;
        return WriteProcessMemory(
                   process_,
                   reinterpret_cast<LPVOID>(address),
                   input,
                   size,
                   &written) &&
               written == size;
#endif
    }

    double read_value(const Candidate& candidate) const noexcept {
        unsigned char data[8]{};
        const TypeInfo info = type_info(candidate.type);

        if (info.size == 0 ||
            !read_memory(candidate.address, data, info.size)) {
            return std::numeric_limits<double>::quiet_NaN();
        }

        return decode(data, candidate.type);
    }

    bool add_candidate(
        ULONG_PTR address,
        TypeId type,
        std::unordered_set<uint64_t>& seen) {
        if (candidates_.size() >= kMaxResults) {
            return false;
        }

        if (seen.insert(candidate_key(address, type)).second) {
            candidates_.push_back({address, type});
        }

        return true;
    }

    template <typename T, typename Predicate>
    bool scan_typed(
        const unsigned char* data,
        size_t length,
        ULONG_PTR base,
        TypeId type,
        Predicate predicate,
        std::unordered_set<uint64_t>& seen) {
        constexpr size_t type_size = sizeof(T);

        for (size_t offset = 0;
             offset + type_size <= length;
             offset += type_size) {
            T raw_value;
            std::memcpy(&raw_value, data + offset, type_size);

            if (predicate(static_cast<double>(raw_value))) {
                if (!add_candidate(base + offset, type, seen)) {
                    return false;
                }
            }
        }

        return true;
    }

    void close_process() noexcept {
        if (process_ != nullptr) {
            CloseHandle(process_);
            process_ = nullptr;
        }
    }
};
