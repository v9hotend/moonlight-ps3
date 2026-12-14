// GameStream /serverinfo: what the host is and whether we are paired.
#pragma once
#include <map>
#include <string>

struct ServerInfo {
	bool ok = false;
	std::string error;
	std::map<std::string, std::string> fields;  // child elements of <root>, e.g. "hostname"

	std::string get(const char *key) const
	{
		auto it = fields.find(key);
		return it == fields.end() ? std::string() : it->second;
	}
};

// Fetches http://host:47989/serverinfo and parses it.
ServerInfo fetch_serverinfo(const std::string &host, const std::string &unique_id);

// Parses a GameStream XML response (exposed for testing).
ServerInfo parse_serverinfo(const std::string &xml);
