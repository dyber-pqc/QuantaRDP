/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Dyber, Inc. */
#pragma once
/* QuantaRDP: native Windows dialogs for the SDL session client (Windows Security sign-in prompt
 * and task dialogs), used from client/SDL/SDL3/dialogs/sdl_dialogs.cpp when
 * QUANTARDP_NATIVE_DIALOGS is defined. Strings are UTF-8; results are malloc'ed. */

/* reason: rdp_auth_reason. Returns 1 accepted (out strings set), 0 cancelled, -1 not handled
 * (the caller shows its own dialog). */
int quantardp_auth_prompt(int reason, const char* title, const char* user, const char* domain, char** outUser,
                          char** outDomain, char** outPassword);

/* Returns 1 accept permanently, 2 accept for this session, 0 reject, -1 not handled. */
int quantardp_cert_prompt(const char* title, const char* message);

/* Returns 1 accept/OK, 0 reject, -1 not handled. */
int quantardp_message_prompt(const char* title, const char* message, int acceptReject);
