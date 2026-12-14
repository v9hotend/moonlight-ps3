// The client's TLS identity for GameStream: an RSA-2048 key and a self-signed
// certificate, created once and kept in /dev_hdd0/moonlight.
#pragma once
#include <string>

struct ClientIdentity {
	std::string cert_pem;
	std::string key_pem;
};

// Loads the identity from dir, or generates and saves a new one (takes a few seconds
// on the PPU). Returns false and sets error on failure.
bool load_or_create_identity(const std::string &dir, ClientIdentity &out, std::string &error);

// Reads/writes a whole small file. read_file returns false if it does not exist.
bool read_file(const std::string &path, std::string &out);
bool write_file(const std::string &path, const std::string &data);
