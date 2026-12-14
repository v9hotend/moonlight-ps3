// User settings in /dev_hdd0/moonlight/settings.txt (key = value lines, # comments).
// A commented default file is written on first run; edit it over FTP.
#pragma once
#include <string>

struct Settings {
	int width = 1920;
	int height = 1080;
	int fps = 60;
	int bitrate_kbps = 15000;
	std::string host;  // address of the PC running Sunshine; empty until set

	// Loads dir/settings.txt, writing a default one if it is missing.
	void load(const std::string &dir);
	// Stores host in dir/settings.txt, keeping the rest of the file.
	void save_host(const std::string &dir, const std::string &new_host);
};
