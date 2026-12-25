#ifndef ov_auth_internal_h
#define ov_auth_internal_h

#include "../include/ov_auth.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

bool ov_auth_i_authenticate_password(ov_auth *self, const char *uuid,
                                     const char *user, const char *password,
                                     bool use_ldap,
                                     ov_ldap_auth_callback callback);

/* For tests only: replace the LDAP of self by ldap (enabled with one,
 * disabled with NULL), e.g. a fake directory. The former one is returned,
 * not freed; the caller owns both and restores the former one before
 * ov_auth_free. Not while logins are checked. */
ov_ldap *ov_auth_i_swap_ldap(ov_auth *self, ov_ldap *ldap);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_auth_internal_h */
