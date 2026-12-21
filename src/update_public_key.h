#pragma once
// Public key allowed to sign releases (see update_signature.h). The committed value is empty: the
// release workflow writes the real key here from the UPDATE_SIGNING_KEY repository secret before it
// builds (see docs/UPDATES.md). The private key never leaves GitHub Secrets.
// Empty means no key: official builds then refuse to compile, and updates cannot be installed.
namespace updates {
inline constexpr const char* ReleaseKeys[] = {
    "",
};
}
