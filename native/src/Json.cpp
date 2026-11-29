#include "Json.h"

#include <charconv>
#include <cmath>

namespace ovl::json
{
	class Parser
	{
	public:
		Parser(const std::string& text, std::string& error) :
			_text(text), _error(error)
		{}

		Value ParseDocument()
		{
			SkipWhitespace();
			Value v = ParseValue();
			SkipWhitespace();
			if (_ok && _pos < _text.size()) {
				Fail("unexpected trailing content");
			}
			if (!_ok) {
				return Value{};
			}
			return v;
		}

	private:
		void Fail(const std::string& message)
		{
			if (!_ok) {
				return;
			}
			_ok = false;
			_error = std::to_string(Line()) + ": " + message;
		}

		int Line() const
		{
			int line = 1;
			for (std::size_t i = 0; i < _pos && i < _text.size(); ++i) {
				if (_text[i] == '\n') {
					++line;
				}
			}
			return line;
		}

		bool AtEnd() const { return _pos >= _text.size(); }
		char Peek() const { return AtEnd() ? '\0' : _text[_pos]; }

		void SkipWhitespace()
		{
			while (!AtEnd()) {
				const char c = _text[_pos];
				if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
					++_pos;
				} else if (c == '/' && _pos + 1 < _text.size() && _text[_pos + 1] == '/') {
					// Line comments are not standard JSON but make hand edited
					// definition files far more pleasant.
					while (!AtEnd() && _text[_pos] != '\n') {
						++_pos;
					}
				} else {
					break;
				}
			}
		}

		bool Consume(char expected)
		{
			if (Peek() != expected) {
				return false;
			}
			++_pos;
			return true;
		}

		Value ParseValue()
		{
			Value v;
			if (!_ok) {
				return v;
			}

			if (++_nodes > 65536) { Fail("maximum JSON value count is 65536"); return v; }
			if (_depth >= 64) { Fail("maximum JSON nesting depth is 64"); return v; }
			struct DepthScope { unsigned& depth; ~DepthScope() { --depth; } } scope{_depth};
			++_depth;
			SkipWhitespace();
			if (AtEnd()) {
				Fail("unexpected end of input");
				return v;
			}

			const char c = Peek();
			switch (c) {
			case '{':
				return ParseObject();
			case '[':
				return ParseArray();
			case '"':
				v._type = Value::Type::String;
				v._string = ParseString();
				return v;
			case 't':
			case 'f':
				return ParseBool();
			case 'n':
				return ParseNull();
			default:
				if (c == '-' || (c >= '0' && c <= '9')) {
					return ParseNumber();
				}
				Fail(std::string("unexpected character '") + c + "'");
				return v;
			}
		}

		Value ParseObject()
		{
			Value v;
			v._type = Value::Type::Object;
			Consume('{');
			SkipWhitespace();

			if (Consume('}')) {
				return v;
			}

			for (;;) {
				SkipWhitespace();
				if (Peek() != '"') {
					Fail("expected a string key");
					return Value{};
				}
				const std::string key = ParseString();
				if (!_ok) {
					return Value{};
				}

				SkipWhitespace();
				if (!Consume(':')) {
					Fail("expected ':' after key");
					return Value{};
				}

				Value child = ParseValue();
				if (!_ok) {
					return Value{};
				}
				if (!v._object.emplace(key, std::move(child)).second) {
					Fail("duplicate object key"); return Value{};
				}

				SkipWhitespace();
				if (Consume(',')) {
					continue;
				}
				if (Consume('}')) {
					return v;
				}
				Fail("expected ',' or '}' in object");
				return Value{};
			}
		}

		Value ParseArray()
		{
			Value v;
			v._type = Value::Type::Array;
			Consume('[');
			SkipWhitespace();

			if (Consume(']')) {
				return v;
			}

			for (;;) {
				Value child = ParseValue();
				if (!_ok) {
					return Value{};
				}
				v._array.push_back(std::move(child));

				SkipWhitespace();
				if (Consume(',')) {
					continue;
				}
				if (Consume(']')) {
					return v;
				}
				Fail("expected ',' or ']' in array");
				return Value{};
			}
		}

		std::string ParseString()
		{
			std::string out;
			Consume('"');

			while (!AtEnd()) {
				const char c = _text[_pos++];
				if (c == '"') {
					return out;
				}
				if (static_cast<unsigned char>(c) < 0x20) { Fail("unescaped control character in string"); return out; }
				if (c != '\\') {
					out.push_back(c);
					continue;
				}

				if (AtEnd()) {
					break;
				}
				const char esc = _text[_pos++];
				switch (esc) {
				case '"': out.push_back('"'); break;
				case '\\': out.push_back('\\'); break;
				case '/': out.push_back('/'); break;
				case 'b': out.push_back('\b'); break;
				case 'f': out.push_back('\f'); break;
				case 'n': out.push_back('\n'); break;
				case 'r': out.push_back('\r'); break;
				case 't': out.push_back('\t'); break;
				case 'u':
					{
						auto hex4 = [&]() -> unsigned {
							if (_pos + 4 > _text.size()) { Fail("truncated \\u escape"); return 0; }
							unsigned cp=0;
							for(int n=0;n<4;++n) {
								const char h=_text[_pos++];unsigned digit=0;
								if(h>='0' && h<='9')digit=h-'0';
								else if(h>='a' && h<='f')digit=h-'a'+10;
								else if(h>='A' && h<='F')digit=h-'A'+10;
								else { Fail("invalid unicode escape"); return 0; }
								cp=(cp<<4)|digit;
							}
							return cp;
						};
						unsigned cp=hex4();if(!_ok)return out;
						if(cp>=0xD800 && cp<=0xDBFF) {
							if(!Consume('\\') || !Consume('u')) {Fail("unpaired high surrogate");return out;}
							const unsigned low=hex4();if(!_ok)return out;
							if(low<0xDC00 || low>0xDFFF) {Fail("invalid low surrogate");return out;}
							cp=0x10000+((cp-0xD800)<<10)+(low-0xDC00);
						} else if(cp>=0xDC00 && cp<=0xDFFF) {Fail("unpaired low surrogate");return out;}
						if(cp<=0x7F)out.push_back(static_cast<char>(cp));
						else if(cp<=0x7FF) {out.push_back(static_cast<char>(0xC0|(cp>>6)));out.push_back(static_cast<char>(0x80|(cp&63)));}
						else if(cp<=0xFFFF) {out.push_back(static_cast<char>(0xE0|(cp>>12)));out.push_back(static_cast<char>(0x80|((cp>>6)&63)));out.push_back(static_cast<char>(0x80|(cp&63)));}
						else {out.push_back(static_cast<char>(0xF0|(cp>>18)));out.push_back(static_cast<char>(0x80|((cp>>12)&63)));out.push_back(static_cast<char>(0x80|((cp>>6)&63)));out.push_back(static_cast<char>(0x80|(cp&63)));}
					}
					break;
				default:
					Fail(std::string("invalid escape '\\") + esc + "'");
					return out;
				}
			}

			Fail("unterminated string");
			return out;
		}

		Value ParseNumber()
		{
			const std::size_t start = _pos;
			Consume('-');
			auto digit = [&] {return Peek()>='0' && Peek()<='9';};
			if(Consume('0')) {
				if(digit()) {Fail("leading zero in number");return Value{};}
			} else {
				if(!digit()) {Fail("number requires integer digits");return Value{};}
				while(digit())++_pos;
			}
			if(Consume('.')) {
				if(!digit()) {Fail("fraction requires digits");return Value{};}
				while(digit())++_pos;
			}
			if(Consume('e') || Consume('E')) {
				if(!Consume('+'))Consume('-');
				if(!digit()) {Fail("exponent requires digits");return Value{};}
				while(digit())++_pos;
			}

			const std::string text = _text.substr(start, _pos - start);
			double d{};
			const auto parsed=std::from_chars(text.data(),text.data()+text.size(),d,std::chars_format::general);
			if (parsed.ec!=std::errc{} || parsed.ptr != text.data()+text.size() || !std::isfinite(d)) {
				Fail("invalid number '" + text + "'");
				return Value{};
			}

			Value v;
			v._type = Value::Type::Number;
			v._number = d;
			return v;
		}

		Value ParseBool()
		{
			Value v;
			if (_text.compare(_pos, 4, "true") == 0) {
				_pos += 4;
				v._type = Value::Type::Bool;
				v._bool = true;
				return v;
			}
			if (_text.compare(_pos, 5, "false") == 0) {
				_pos += 5;
				v._type = Value::Type::Bool;
				v._bool = false;
				return v;
			}
			Fail("invalid literal");
			return v;
		}

		Value ParseNull()
		{
			Value v;
			if (_text.compare(_pos, 4, "null") == 0) {
				_pos += 4;
				return v;
			}
			Fail("invalid literal");
			return v;
		}

		const std::string& _text;
		std::string& _error;
		std::size_t _pos{ 0 };
		unsigned _depth{}, _nodes{};
		bool _ok{ true };
	};

	Value Value::Parse(const std::string& text, std::string& error)
	{
		error.clear();
		if(text.size()>1024*1024) {error="1: JSON exceeds 1 MiB";return Value{};}
		Parser parser(text, error);
		return parser.ParseDocument();
	}
}
