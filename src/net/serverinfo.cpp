#include "serverinfo.h"

#include <string.h>
#include <expat.h>

#include "http_client.h"

namespace {
struct ParseState {
	ServerInfo *info;
	int depth = 0;
	std::string current;  // element name at depth 2 (direct child of <root>)
	std::string text;
	std::string status_code, status_message;
};

void XMLCALL on_start(void *ud, const XML_Char *name, const XML_Char **attrs)
{
	ParseState *st = (ParseState *)ud;
	st->depth++;
	if (st->depth == 1) {
		for (int i = 0; attrs[i]; i += 2) {
			if (!strcmp(attrs[i], "status_code"))
				st->status_code = attrs[i + 1];
			else if (!strcmp(attrs[i], "status_message"))
				st->status_message = attrs[i + 1];
		}
	} else if (st->depth == 2) {
		st->current = name;
		st->text.clear();
	}
}

void XMLCALL on_end(void *ud, const XML_Char *name)
{
	ParseState *st = (ParseState *)ud;
	if (st->depth == 2 && !st->current.empty())
		st->info->fields[st->current] = st->text;
	st->depth--;
}

void XMLCALL on_text(void *ud, const XML_Char *s, int len)
{
	ParseState *st = (ParseState *)ud;
	if (st->depth == 2)
		st->text.append(s, len);
}
}  // namespace

ServerInfo parse_serverinfo(const std::string &xml)
{
	ServerInfo info;
	ParseState st;
	st.info = &info;

	XML_Parser p = XML_ParserCreate("UTF-8");
	XML_SetUserData(p, &st);
	XML_SetElementHandler(p, on_start, on_end);
	XML_SetCharacterDataHandler(p, on_text);
	if (XML_Parse(p, xml.data(), (int)xml.size(), 1) == XML_STATUS_ERROR) {
		info.error = std::string("XML error: ") + XML_ErrorString(XML_GetErrorCode(p));
		XML_ParserFree(p);
		return info;
	}
	XML_ParserFree(p);

	if (st.status_code != "200") {
		info.error = "host status " + st.status_code + ": " + st.status_message;
		return info;
	}
	info.ok = true;
	return info;
}

ServerInfo fetch_serverinfo(const std::string &host, const std::string &unique_id)
{
	HttpResponse r = http_get(host, 47989,
	                          "/serverinfo?uniqueid=" + unique_id + "&uuid=0123456789abcdef",
	                          5000);
	if (r.status == 0) {
		ServerInfo info;
		info.error = r.error;
		return info;
	}
	if (r.status != 200) {
		ServerInfo info;
		info.error = "HTTP " + std::to_string(r.status);
		return info;
	}
	return parse_serverinfo(r.body);
}
