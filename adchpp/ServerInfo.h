/*
 * Copyright (C) 2006-2025 Jacek Sieka, arnetheduck on gmail point com
 * Copyright (C) 2026 iceman50
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#ifndef ADCHPP_SERVER_INFO_H
#define ADCHPP_SERVER_INFO_H

// TLS minimum protocol version constants from OpenSSL:
// https://github.com/openssl/openssl/blob/openssl-3.0.0/include/openssl/prov_ssl.h#L23-L26
// https://www.openssl.org/docs/man1.1.1/man3/SSL_CTX_set_min_proto_version.html

#define TLS1_VERSION	0x0301
#define TLS1_1_VERSION	0x0302
#define TLS1_2_VERSION	0x0303
#define TLS1_3_VERSION	0x0304

namespace adchpp {

// TLS settings used by a secure listener that doesn't set its own.

/** TLS 1.2 and earlier cipher suites (OpenSSL syntax). Every one is forward secret, so a recording of a session
 * can't be decrypted later with a stolen or broken server key; all but the last also authenticate what they
 * encrypt. The last one is the CBC suite older clients need. TLS 1.3 suites are always forward secret. */
const char DEFAULT_TLS12_CIPHERS[] =
	"ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-RSA-AES256-GCM-SHA384:"
	"ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305:"
	"ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256:"
	"ECDHE-RSA-AES128-SHA256";

/** TLS 1.3 key exchange groups (OpenSSL 3.5 group list syntax) in order of preference. The hybrid of X25519 and
 * ML-KEM-768 comes first, so a recording of a session stays unreadable to a future quantum computer, and
 * classical groups follow for clients without it. "?" skips a group the library doesn't have and "*" sends
 * a key share for it in the first message. This is OpenSSL 3.5's own default list with the P-256 hybrid added. */
const char DEFAULT_TLS_GROUPS[] =
	"?*X25519MLKEM768:?SecP256r1MLKEM768/?*X25519:?secp256r1/?X448:?secp384r1:?secp521r1/?ffdhe2048:?ffdhe3072";

struct ServerInfo {
	// BindAddress remains supported for existing configurations. The
	// family-specific values allow one logical listener to create independent
	// IPv4 and IPv6 sockets with IPV6_V6ONLY enabled.
	std::string ip;
	std::string bind4;
	std::string bind6;
	std::string address4;
	std::string address6;
	std::string port;

	struct TLSInfo {
		std::string cert;
		std::string pkey;
		std::string trustedPath;
		std::string dh; // optional: only needed by DHE cipher suites, which the default list has none of

		std::string cipherSuites13;
		std::string cipherSuites12; // empty: DEFAULT_TLS12_CIPHERS; "DEFAULT" is OpenSSL's own list
		std::string groups; // empty: DEFAULT_TLS_GROUPS; "DEFAULT" is OpenSSL's own list
		int minVersion = TLS1_2_VERSION; // TLS 1.2+ by default
		int securityLevel = 1; // minimum of 80 bits of security
	private:
		friend struct ServerInfo;
		bool secure() const {
			return !cert.empty() && !pkey.empty() && !trustedPath.empty();
		}
	} TLSParams;
	bool secure() const { return TLSParams.secure(); }
};

}

#endif
