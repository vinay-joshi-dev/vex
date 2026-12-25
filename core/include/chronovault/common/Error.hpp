#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <utility>

namespace chronovault {

enum class ErrorCode {
    Ok = 0,
    InvalidArgument,
    NotFound,
    AlreadyExists,
    PermissionDenied,
    IoError,
    DiskFull,
    DatabaseError,
    DatabaseLocked,
    CorruptedData,
    HashMismatch,
    CompressionError,
    DecompressionLimitExceeded,
    CryptoError,
    AuthenticationFailed,
    PassphraseRequired,
    InvalidSnapshot,
    Cancelled,
    RecoveryRequired,
    VaultLocked,
    InternalError
};

[[nodiscard]] constexpr std::string_view error_code_name(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::Ok: return "Ok";
        case ErrorCode::InvalidArgument: return "InvalidArgument";
        case ErrorCode::NotFound: return "NotFound";
        case ErrorCode::AlreadyExists: return "AlreadyExists";
        case ErrorCode::PermissionDenied: return "PermissionDenied";
        case ErrorCode::IoError: return "IoError";
        case ErrorCode::DiskFull: return "DiskFull";
        case ErrorCode::DatabaseError: return "DatabaseError";
        case ErrorCode::DatabaseLocked: return "DatabaseLocked";
        case ErrorCode::CorruptedData: return "CorruptedData";
        case ErrorCode::HashMismatch: return "HashMismatch";
        case ErrorCode::CompressionError: return "CompressionError";
        case ErrorCode::DecompressionLimitExceeded: return "DecompressionLimitExceeded";
        case ErrorCode::CryptoError: return "CryptoError";
        case ErrorCode::AuthenticationFailed: return "AuthenticationFailed";
        case ErrorCode::PassphraseRequired: return "PassphraseRequired";
        case ErrorCode::InvalidSnapshot: return "InvalidSnapshot";
        case ErrorCode::Cancelled: return "Cancelled";
        case ErrorCode::RecoveryRequired: return "RecoveryRequired";
        case ErrorCode::VaultLocked: return "VaultLocked";
        case ErrorCode::InternalError: return "InternalError";
    }
    return "Unknown";
}

struct Error {
    ErrorCode code{ErrorCode::InternalError};
    std::string message;
    std::string context;

    [[nodiscard]] std::string format() const {
        std::string out{error_code_name(code)};
        out += ": ";
        out += message;
        if (!context.empty()) {
            out += " [";
            out += context;
            out += "]";
        }
        return out;
    }
};

template <typename T>
using Result = std::expected<T, Error>;

using VoidResult = std::expected<void, Error>;

[[nodiscard]] inline std::unexpected<Error> fail(
    ErrorCode code,
    std::string message,
    std::string context = {}) {
    return std::unexpected<Error>(Error{code, std::move(message), std::move(context)});
}

}  // namespace chronovault
