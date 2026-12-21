# text-jsonl

Strings holding a comma, a double quote, a line feed, a carriage return, a tab, a
backslash, a control character and text outside ASCII. Pins SPEC 5.2 (valid JSON
strings, one record per line however many line feeds the text holds), 5.3 (RFC 4180:
quoted only when holding a comma, a quote, a CR or an LF, quotes doubled) and 5 (UTF-8).
