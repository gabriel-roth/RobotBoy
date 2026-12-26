#pragma once

// Pinned hashes compare output bit for bit, so they hold only for the
// compiler and math library they were recorded with: Apple Silicon, with
// Apple's clang. Elsewhere rounding differs in the last bits.
#if defined(__APPLE__) && defined(__aarch64__)
constexpr bool kPinnedHashesApply = true;
#else
constexpr bool kPinnedHashesApply = false;
#endif
