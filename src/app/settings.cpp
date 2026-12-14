#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // main.cpp

static const char *kDefaultFile =
    "# Moonlight PS3 settings. Lines are  key = value ; '#' starts a comment.\n"
    "#\n"
    "# Address (IP or name) of the PC running Sunshine. You can also set it in the app with L1.\n"
    "host =\n"
    "# Stream resolution: 1080 (1920x1080) or 720 (1280x720). The PC's display switches to it while\n"
    "# streaming. If 1080 stutters, try 720 or fps = 30.\n"
    "resolution = 1080\n"
    "# Frames per second: 60 or 30.\n"
    "fps = 60\n"
    "# Video bitrate in kbit/s (higher = sharper, but more work for the PS3's decoder).\n"
    "bitrate = 15000\n";

void Settings::load(const std::string &dir)
{
	std::string path = dir + "/settings.txt";
	FILE *f = fopen(path.c_str(), "r");
	if (!f) {
		f = fopen(path.c_str(), "w");
		if (f) {
			fputs(kDefaultFile, f);
			fclose(f);
		}
		f = fopen(path.c_str(), "r");
	}
	if (f) {
		char line[256];
		while (fgets(line, sizeof line, f)) {
			char *hash = strchr(line, '#');
			if (hash)
				*hash = 0;
			char key[64], val[64];
			if (sscanf(line, " %63[a-z_] = %63s", key, val) != 2)
				continue;
			if (!strcmp(key, "host")) {
				host = val;
				continue;
			}
			int v = atoi(val);
			if (!strcmp(key, "resolution")) {
				if (v == 720) {
					width = 1280;
					height = 720;
				} else if (v == 1080) {
					width = 1920;
					height = 1080;
				}
			} else if (!strcmp(key, "fps") && (v == 30 || v == 60)) {
				fps = v;
			} else if (!strcmp(key, "bitrate") && v >= 1000 && v <= 100000) {
				bitrate_kbps = v;
			}
		}
		fclose(f);
	}
	log_line("settings: %dx%d@%d, %d kbps, host '%s'", width, height, fps, bitrate_kbps,
	         host.c_str());
}

void Settings::save_host(const std::string &dir, const std::string &new_host)
{
	host = new_host;
	std::string path = dir + "/settings.txt", out;
	bool replaced = false;
	FILE *f = fopen(path.c_str(), "r");
	if (f) {
		char line[256];
		while (fgets(line, sizeof line, f)) {
			char key[16];
			if (!replaced && sscanf(line, " %15[a-z_] =", key) == 1 && !strcmp(key, "host")) {
				out += "host = " + host + "\n";
				replaced = true;
			} else {
				out += line;
			}
		}
		fclose(f);
	}
	if (!replaced)
		out += "host = " + host + "\n";
	f = fopen(path.c_str(), "w");
	if (f) {
		fputs(out.c_str(), f);
		fclose(f);
	}
	log_line("settings: host set to '%s'", host.c_str());
}
