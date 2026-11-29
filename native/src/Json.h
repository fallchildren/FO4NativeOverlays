// Minimal dependency-free JSON reader.
//
// commonlibf4 has no JSON support and pulling in a library for a few small
// definition files is not worth it. This parser is strict enough for config
// and reports the line number on error, which matters because these files are
// hand edited and hot reloaded.

#pragma once

#include <map>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace ovl::json
{
	class Value;
	using Object = std::map<std::string, Value>;
	using Array = std::vector<Value>;

	class Value
	{
	public:
		enum class Type
		{
			Null,
			Bool,
			Number,
			String,
			Array,
			Object
		};

		Value() = default;

		Type GetType() const noexcept { return _type; }

		bool IsNull() const noexcept { return _type == Type::Null; }
		bool IsBool() const noexcept { return _type == Type::Bool; }
		bool IsNumber() const noexcept { return _type == Type::Number; }
		bool IsString() const noexcept { return _type == Type::String; }
		bool IsArray() const noexcept { return _type == Type::Array; }
		bool IsObject() const noexcept { return _type == Type::Object; }

		bool AsBool(bool fallback = false) const noexcept
		{
			if (_type == Type::Bool) {
				return _bool;
			}
			return fallback;
		}

		double AsDouble(double fallback = 0.0) const noexcept
		{ return _type == Type::Number ? _number : fallback; }

		float AsFloat(float fallback = 0.0f) const noexcept
		{
			if (_type == Type::Number) {
				if (_number > std::numeric_limits<float>::max()) return std::numeric_limits<float>::infinity();
				if (_number < -std::numeric_limits<float>::max()) return -std::numeric_limits<float>::infinity();
				return static_cast<float>(_number);
			}
			if (_type == Type::Bool) {
				return _bool ? 1.0f : 0.0f;
			}
			return fallback;
		}

		int AsInt(int fallback = 0) const noexcept
		{
			if (_type == Type::Number && _number >= std::numeric_limits<int>::min() &&
				_number <= std::numeric_limits<int>::max()) {
				return static_cast<int>(_number);
			}
			return fallback;
		}

		const std::string& AsString() const noexcept { return _string; }

		const Array& AsArray() const noexcept { return _array; }
		const Object& AsObject() const noexcept { return _object; }

		// Returns nullptr when the key is absent or this is not an object.
		const Value* Find(const std::string& key) const noexcept
		{
			if (_type != Type::Object) {
				return nullptr;
			}
			const auto it = _object.find(key);
			return it == _object.end() ? nullptr : &it->second;
		}

		// Convenience accessors with defaults so callers stay short.
		float GetFloat(const std::string& key, float fallback = 0.0f) const noexcept
		{
			const auto* v = Find(key);
			return v ? v->AsFloat(fallback) : fallback;
		}

		int GetInt(const std::string& key, int fallback = 0) const noexcept
		{
			const auto* v = Find(key);
			return v ? v->AsInt(fallback) : fallback;
		}

		bool GetBool(const std::string& key, bool fallback = false) const noexcept
		{
			const auto* v = Find(key);
			return v ? v->AsBool(fallback) : fallback;
		}

		std::string GetString(const std::string& key, const std::string& fallback = {}) const
		{
			const auto* v = Find(key);
			return (v && v->IsString()) ? v->AsString() : fallback;
		}

		// Parses `text`. On failure returns a null Value and fills `error`
		// with "<line>: <message>".
		static Value Parse(const std::string& text, std::string& error);

	private:
		Type _type{ Type::Null };
		bool _bool{ false };
		double _number{ 0.0 };
		std::string _string;
		Array _array;
		Object _object;

		friend class Parser;
	};
}
