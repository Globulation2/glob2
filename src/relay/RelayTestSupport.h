// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 glob2 contributors

#pragma once

// Helpers for the relay tests: fixture files, and the protocol package's deterministic
// TEST-ONLY ML-DSA-87 key (SHA-256 of "glob2 protocol fixture key, TEST ONLY", see
// services/online/packages/protocol/scripts/fixtureFiles.ts) to sign tickets of our own.

#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include "../../third_party/mldsa-native/mldsa_native.h"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "TicketVerifier.h"

namespace RelayTest
{
	inline std::string fixtureDir()
	{
		if (const char* dir = std::getenv("GLOB2_RELAY_FIXTURES"))
			return dir;
#ifdef RELAY_FIXTURE_DIR
		return RELAY_FIXTURE_DIR;
#else
		return "test/fixtures/relay-tickets";
#endif
	}

	inline std::string readFixture(const std::string& name)
	{
		std::ifstream in(fixtureDir() + "/" + name, std::ios::binary);
		if (!in)
			throw std::runtime_error("missing fixture " + name);
		return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	}

	/// An ML-DSA-87 private key from a 32-byte seed.
	class SigningKey
	{
	public:
		explicit SigningKey(const std::vector<std::uint8_t>& seed)
		{
			if (seed.size() != MLDSA87_SEEDBYTES || glob2_test_mldsa_keypair_internal(pub, secret, seed.data()) != 0)
				throw std::runtime_error("invalid ML-DSA-87 fixture seed");
		}
		SigningKey(const SigningKey&) = delete;
		SigningKey& operator=(const SigningKey&) = delete;

		/// The protocol package's fixture key.
		static std::vector<std::uint8_t> fixtureSeed()
		{
			const std::string phrase = "glob2 protocol fixture key, TEST ONLY";
			std::vector<std::uint8_t> seed(32);
			unsigned int length = 0;
			EVP_Digest(phrase.data(), phrase.size(), seed.data(), &length, EVP_sha256(), nullptr);
			return seed;
		}

		std::string publicBytes() const { return Relay::base64UrlEncode(pub, sizeof(pub)); }

		std::string jwk(const std::string& kid) const
		{
			return nlohmann::json{{"kty","AKP"},{"pub",publicBytes()},{"alg","ML-DSA-87"},
			                      {"kid",kid},{"use","sig"}}.dump();
		}

		std::string sign(const nlohmann::json& header, const nlohmann::json& claims) const
		{
			const std::string h = header.dump(), c = claims.dump();
			const std::string input = Relay::base64UrlEncode(reinterpret_cast<const std::uint8_t*>(h.data()), h.size()) +
			                          "." +
			                          Relay::base64UrlEncode(reinterpret_cast<const std::uint8_t*>(c.data()), c.size());
			std::uint8_t signature[MLDSA87_BYTES];
			const std::uint8_t prefix[2] = {0, 0}; // Pure ML-DSA with empty context.
			const std::uint8_t randomness[MLDSA87_RNDBYTES] = {};
			if (glob2_test_mldsa_signature_internal(signature, reinterpret_cast<const uint8_t*>(input.data()),
			                                        input.size(), prefix, sizeof(prefix), randomness, secret, 0) != 0)
				throw std::runtime_error("could not sign fixture");
			return input + "." + Relay::base64UrlEncode(signature, sizeof(signature));
		}
	private:
		std::uint8_t pub[MLDSA87_PUBLICKEYBYTES], secret[MLDSA87_SECRETKEYBYTES];
	};

	inline nlohmann::json ticketHeader(const std::string& kid = "fixture-key-1")
	{
		return {{"alg", "ML-DSA-87"}, {"typ", "glob2-match+jwt"}, {"kid", kid}};
	}

	/// The fixture claims (valid at 1790000060).
	inline nlohmann::json fixtureClaims()
	{
		return nlohmann::json::parse(readFixture("expected-claims.json"));
	}
}
