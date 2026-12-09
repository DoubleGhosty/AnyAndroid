// org.apache.harmony.xml.ExpatParser and ExpatAttributes natives on Expat 2.7.1
// (runtime/third_party/expat), ported from libcore's
// luni/src/main/native/org_apache_harmony_xml_ExpatParser.cpp of android-17.0.0_r1,
// each signature checked against core-libart.jar of Android 17. They serve SAX
// (javax.xml.parsers.SAXParser, ExpatReader) and android.util.Xml.parse.
//
// Same parser setup (XML_ParserCreateNS with '|' and the URI|local|prefix
// triplets, the same handlers), same element-name splitting, same UTF-8 to
// UTF-16 conversion into a reused char[] for text and comments, same
// ExpatException message (XML_ErrorString). Differences, none visible to Java:
// - the parser and the attribute sets are HandleTable handles (0x1135, 0x1136),
//   not addresses; the attributes Expat passes to startElement are copied into
//   a set that lives for the callback, cloneAttributes copies them again;
// - names are interned with the runtime's String.intern table directly (AOSP
//   keeps a per-parser cache of global references in front of it);
// - a Java exception thrown by a callback is a C++ exception here: it is caught
//   before it can unwind through Expat's C frames, kept as the pending
//   exception (the JNI ExceptionCheck of AOSP: the following callbacks do
//   nothing) and rethrown once XML_Parse returns;
// - Java strings are read as UTF-8, not JNI's modified UTF-8 (they only differ
//   for U+0000 and supplementary characters, which Expat reports in UTF-8).
#include <expat.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/text.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

// ParsingContext of AOSP: shared by a parser and the external entity parsers
// created from it (XML_ExternalEntityParserCreate copies the user data).
struct Context {
  Runtime* rt = nullptr;
  bool process_namespaces = false;
  Handle object = kNull;  // the Java parser of the running append (a root: an argument of its native)
  rt::GlobalRef buffer;   // char[] passed to text() and comment(), reused while large enough
  int32_t buffer_size = -1;
  std::vector<Handle> string_stack;  // interned strings, kept alive by the runtime's intern table
  std::exception_ptr pending;        // the Java exception a callback threw
};

struct Parser {
  XML_Parser parser = nullptr;
  std::shared_ptr<Context> context;
  std::shared_ptr<Parser> parent;  // an entity parser must not outlive its parent (Expat)
  ~Parser() {
    if (parser) XML_ParserFree(parser);
  }
};

// A null-terminated char** of name, value pairs in AOSP.
struct AttributeSet {
  std::vector<std::string> strings;  // name 0, value 0, name 1, ...
};

HandleTable<Parser>& parsers() {
  static auto* t = new HandleTable<Parser>(0x1135);  // never destroyed
  return *t;
}

HandleTable<AttributeSet>& attribute_sets() {
  static auto* t = new HandleTable<AttributeSet>(0x1136);  // never destroyed
  return *t;
}

std::shared_ptr<Parser> parser_of(Runtime& rt, int64_t pointer) {
  auto p = parsers().get(pointer);
  if (!p) rt.throw_new("Ljava/lang/IllegalStateException;", "analyseur Expat déjà libéré");
  return p;
}

std::shared_ptr<AttributeSet> attributes_of(Runtime& rt, int64_t pointer) {
  auto a = attribute_sets().get(pointer);
  if (!a) rt.throw_new("Ljava/lang/IllegalStateException;", "attributs Expat déjà libérés");
  return a;
}

Context& context_of(void* data) { return *static_cast<Context*>(data); }

// Every callback: nothing once an exception is pending, and no C++ exception
// ever leaves for Expat's C code.
template <class F>
void guarded(Context& c, F&& f) {
  if (c.pending) return;
  try {
    f();
  } catch (...) {
    c.pending = std::current_exception();
  }
}

Handle intern(Runtime& rt, const char* s) { return s ? rt.intern(text::utf8_to_utf16(s)) : kNull; }

// NewStringUTF: null for a null pointer.
Handle new_string_or_null(Runtime& rt, const char* s) { return s ? rt.new_string_utf8(s) : kNull; }

uint32_t lo(int64_t v) { return uint32_t(uint64_t(v)); }
uint32_t hi(int64_t v) { return uint32_t(uint64_t(v) >> 32); }

// ExpatElementName: "uri|localName|prefix", "uri|localName" or "localName",
// split as strtok_r does (empty fields are skipped).
struct ElementName {
  std::string uri, local_name, prefix;

  explicit ElementName(std::string_view s) {
    std::vector<std::string> tokens;  // the first three strtok_r calls
    size_t i = 0;
    while (tokens.size() < 3) {
      while (i < s.size() && s[i] == '|') ++i;
      if (i >= s.size()) break;
      size_t end = std::min(s.find('|', i), s.size());
      tokens.emplace_back(s.substr(i, end - i));
      i = end;
    }
    if (tokens.size() == 3) {
      uri = tokens[0], local_name = tokens[1], prefix = tokens[2];
    } else if (tokens.size() == 2) {
      uri = tokens[0], local_name = tokens[1];
    } else if (tokens.size() == 1) {
      local_name = tokens[0];
    }
  }

  Handle qname(Runtime& rt) const {
    if (prefix.empty()) return intern(rt, local_name.c_str());
    return intern(rt, (prefix + ":" + local_name).c_str());
  }

  bool matches(const std::string& u, const std::string& l) const { return u == uri && l == local_name; }

  bool matches_qname(const std::string& qname) const {
    size_t colon = qname.rfind(':');
    if (colon == std::string::npos || prefix.empty()) return qname == local_name;
    return prefix.size() == colon && qname.compare(0, colon, prefix) == 0 && qname.compare(colon + 1, std::string::npos, local_name) == 0;
  }
};

// fillBuffer and bufferAndInvoke: UTF-8 to UTF-16 into the reused char[]
// (byteLength chars, never fewer than the UTF-16 length), then text or comment.
void buffer_and_invoke(Context& c, const char* name, const char* utf8, size_t length) {
  guarded(c, [&] {
    Runtime& rt = *c.rt;
    if (c.buffer_size < int64_t(length)) {
      c.buffer = rt::GlobalRef();
      c.buffer = rt::GlobalRef(rt, rt.new_array("[C", int32_t(length)));
      c.buffer_size = int32_t(length);
    }
    std::u16string chars = text::utf8_to_utf16(std::string_view(utf8, length));
    rt::ArrayObject& buffer = rt.array(c.buffer.get(), "tampon");
    std::memcpy(buffer.data.data(), chars.data(), chars.size() * 2);
    rt.call_virtual(c.object, name, "([CI)V", {c.buffer.get(), uint32_t(chars.size())});
  });
}

void XMLCALL start_element(void* data, const char* element_name, const char** attributes) {
  Context& c = context_of(data);
  guarded(c, [&] {
    Runtime& rt = *c.rt;
    auto set = std::make_shared<AttributeSet>();
    int count = 0;
    while (attributes[count * 2]) {
      set->strings.emplace_back(attributes[count * 2]);
      set->strings.emplace_back(attributes[count * 2 + 1]);
      ++count;
    }
    ElementName e(element_name);
    Handle empty = rt.intern(u"");
    Handle uri = c.process_namespaces ? intern(rt, e.uri.c_str()) : empty;
    Handle local_name = c.process_namespaces ? intern(rt, e.local_name.c_str()) : empty;
    Handle qname = e.qname(rt);
    c.string_stack.push_back(qname);
    c.string_stack.push_back(uri);
    c.string_stack.push_back(local_name);
    int64_t pointer = attribute_sets().add(set);
    struct Remove {
      int64_t pointer;
      ~Remove() { attribute_sets().remove(pointer); }
    } remove{pointer};
    rt.call_virtual(c.object, "startElement", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;JI)V",
                    {uri, local_name, qname, lo(pointer), hi(pointer), uint32_t(count)});
  });
}

Handle pop(Context& c) {
  if (c.string_stack.empty()) return kNull;
  Handle h = c.string_stack.back();
  c.string_stack.pop_back();
  return h;
}

void XMLCALL end_element(void* data, const char*) {
  Context& c = context_of(data);
  guarded(c, [&] {
    Handle local_name = pop(c);
    Handle uri = pop(c);
    Handle qname = pop(c);
    c.rt->call_virtual(c.object, "endElement", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
                       {uri, local_name, qname});
  });
}

void XMLCALL text_handler(void* data, const char* characters, int length) {
  buffer_and_invoke(context_of(data), "text", characters, size_t(length));
}

void XMLCALL comment_handler(void* data, const char* comment) {
  buffer_and_invoke(context_of(data), "comment", comment, std::strlen(comment));
}

void XMLCALL start_namespace(void* data, const char* prefix, const char* uri) {
  Context& c = context_of(data);
  guarded(c, [&] {
    Runtime& rt = *c.rt;
    Handle interned_prefix = prefix ? intern(rt, prefix) : rt.intern(u"");
    Handle interned_uri = uri ? intern(rt, uri) : rt.intern(u"");
    c.string_stack.push_back(interned_prefix);
    rt.call_virtual(c.object, "startNamespace", "(Ljava/lang/String;Ljava/lang/String;)V",
                    {interned_prefix, interned_uri});
  });
}

void XMLCALL end_namespace(void* data, const char*) {
  Context& c = context_of(data);
  guarded(c, [&] { c.rt->call_virtual(c.object, "endNamespace", "(Ljava/lang/String;)V", {pop(c)}); });
}

void XMLCALL start_cdata(void* data) {
  Context& c = context_of(data);
  guarded(c, [&] { c.rt->call_virtual(c.object, "startCdata", "()V"); });
}

void XMLCALL end_cdata(void* data) {
  Context& c = context_of(data);
  guarded(c, [&] { c.rt->call_virtual(c.object, "endCdata", "()V"); });
}

void XMLCALL start_dtd(void* data, const char* name, const char* system_id, const char* public_id, int) {
  Context& c = context_of(data);
  guarded(c, [&] {
    Runtime& rt = *c.rt;
    Handle java_name = intern(rt, name);
    Handle java_public_id = intern(rt, public_id);
    Handle java_system_id = intern(rt, system_id);
    rt.call_virtual(c.object, "startDtd", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
                    {java_name, java_public_id, java_system_id});
  });
}

void XMLCALL end_dtd(void* data) {
  Context& c = context_of(data);
  guarded(c, [&] { c.rt->call_virtual(c.object, "endDtd", "()V"); });
}

void XMLCALL processing_instruction(void* data, const char* target, const char* instruction_data) {
  Context& c = context_of(data);
  guarded(c, [&] {
    Runtime& rt = *c.rt;
    Handle java_target = intern(rt, target);
    Handle java_data = new_string_or_null(rt, instruction_data);
    rt.call_virtual(c.object, "processingInstruction", "(Ljava/lang/String;Ljava/lang/String;)V",
                    {java_target, java_data});
  });
}

// The Java parser creates an entity parser (createEntityParser), feeds it
// (append on the same context) and releases it (releaseParser).
int XMLCALL handle_external_entity(XML_Parser parser, const char* context, const char*, const char* system_id,
                                   const char* public_id) {
  Context& c = context_of(XML_GetUserData(parser));
  if (c.pending) return XML_STATUS_ERROR;
  guarded(c, [&] {
    Runtime& rt = *c.rt;
    Handle java_system_id = new_string_or_null(rt, system_id);
    Handle java_public_id = new_string_or_null(rt, public_id);
    Handle java_context = new_string_or_null(rt, context);
    rt.call_virtual(c.object, "handleExternalEntity", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
                    {java_context, java_public_id, java_system_id});
  });
  return c.pending ? XML_STATUS_ERROR : XML_STATUS_OK;
}

void XMLCALL unparsed_entity_decl(void* data, const char* name, const char*, const char* system_id,
                                  const char* public_id, const char* notation_name) {
  Context& c = context_of(data);
  guarded(c, [&] {
    Runtime& rt = *c.rt;
    Handle java_name = new_string_or_null(rt, name);
    Handle java_public_id = new_string_or_null(rt, public_id);
    Handle java_system_id = new_string_or_null(rt, system_id);
    Handle java_notation_name = new_string_or_null(rt, notation_name);
    rt.call_virtual(c.object, "unparsedEntityDecl",
                    "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
                    {java_name, java_public_id, java_system_id, java_notation_name});
  });
}

void XMLCALL notation_decl(void* data, const char* name, const char*, const char* system_id, const char* public_id) {
  Context& c = context_of(data);
  guarded(c, [&] {
    Runtime& rt = *c.rt;
    Handle java_name = new_string_or_null(rt, name);
    Handle java_public_id = new_string_or_null(rt, public_id);
    Handle java_system_id = new_string_or_null(rt, system_id);
    rt.call_virtual(c.object, "notationDecl", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
                    {java_name, java_public_id, java_system_id});
  });
}

uint64_t initialize(Runtime& rt, NativeArgs& a) {
  std::string encoding = rt.string_utf8(a.h(1));
  bool process_namespaces = a.z(2);
  auto context = std::make_shared<Context>();
  context->rt = &rt;
  context->process_namespaces = process_namespaces;
  XML_Parser parser = process_namespaces ? XML_ParserCreateNS(encoding.c_str(), '|') : XML_ParserCreate(encoding.c_str());
  if (!parser) rt.throw_new("Ljava/lang/OutOfMemoryError;");
  if (process_namespaces) {
    XML_SetNamespaceDeclHandler(parser, start_namespace, end_namespace);
    XML_SetReturnNSTriplet(parser, 1);
  }
  XML_SetCdataSectionHandler(parser, start_cdata, end_cdata);
  XML_SetCharacterDataHandler(parser, text_handler);
  XML_SetCommentHandler(parser, comment_handler);
  XML_SetDoctypeDeclHandler(parser, start_dtd, end_dtd);
  XML_SetElementHandler(parser, start_element, end_element);
  XML_SetExternalEntityRefHandler(parser, handle_external_entity);
  XML_SetNotationDeclHandler(parser, notation_decl);
  XML_SetProcessingInstructionHandler(parser, processing_instruction);
  XML_SetUnparsedEntityDeclHandler(parser, unparsed_entity_decl);
  XML_SetUserData(parser, context.get());
  auto p = std::make_shared<Parser>();
  p->parser = parser;
  p->context = std::move(context);
  return rt::ret_long(parsers().add(std::move(p)));
}

// append of AOSP: the Java parser receives the callbacks of this call (an
// entity parser's own object while it parses its entity); an ExpatException
// when Expat fails without a pending Java exception.
void append(Runtime& rt, Handle object, int64_t pointer, std::vector<uint8_t> bytes, bool is_final) {
  auto p = parser_of(rt, pointer);
  Context& c = *p->context;
  if (bytes.size() > size_t(INT_MAX)) rt.throw_new("Ljava/lang/OutOfMemoryError;");
  Handle previous = c.object;
  c.object = object;
  XML_Status status = XML_Parse(p->parser, reinterpret_cast<const char*>(bytes.data()), int(bytes.size()),
                                is_final ? XML_TRUE : XML_FALSE);
  c.object = previous;
  if (std::exception_ptr pending = std::exchange(c.pending, nullptr)) std::rethrow_exception(pending);
  if (status == XML_STATUS_ERROR) {
    rt.throw_new("Lorg/apache/harmony/xml/ExpatException;", XML_ErrorString(XML_GetErrorCode(p->parser)));
  }
}

// The bytes of an array region (ScopedByteArrayRO and ScopedCharArrayRO copy
// or pin them; a copy here, so that a callback cannot change them under Expat).
std::vector<uint8_t> region(Runtime& rt, Handle array, int32_t offset, int32_t count, size_t width) {
  rt::ArrayObject& arr = rt.array(array, "xml");
  if (offset < 0 || count < 0 || int64_t(offset) + count > int64_t(arr.length)) {
    rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;");
  }
  const uint8_t* start = arr.data.data() + size_t(offset) * width;
  return std::vector<uint8_t>(start, start + size_t(count) * width);
}

// The attributes of the set at index (ExpatAttributes's index is checked by
// the Java side against the length; a bad one is refused rather than read).
const std::string& attribute(Runtime& rt, const AttributeSet& set, int32_t index, int part) {
  if (index < 0 || size_t(index) * 2 + 1 >= set.strings.size()) rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;");
  return set.strings[size_t(index) * 2 + part];
}

int32_t index_for_qname(Runtime& rt, int64_t pointer, Handle qname) {
  std::string q = rt.string_utf8(qname);
  auto set = attributes_of(rt, pointer);
  for (size_t i = 0; i * 2 < set->strings.size(); ++i) {
    if (ElementName(set->strings[i * 2]).matches_qname(q)) return int32_t(i);
  }
  return -1;
}

int32_t index_for_name(Runtime& rt, int64_t pointer, Handle uri, Handle local_name) {
  std::string u = rt.string_utf8(uri);
  std::string l = rt.string_utf8(local_name);
  auto set = attributes_of(rt, pointer);
  for (size_t i = 0; i * 2 < set->strings.size(); ++i) {
    if (ElementName(set->strings[i * 2]).matches(u, l)) return int32_t(i);
  }
  return -1;
}

Handle value_by_index(Runtime& rt, int64_t pointer, int32_t index) {
  auto set = attributes_of(rt, pointer);
  return rt.new_string_utf8(attribute(rt, *set, index, 1));
}

}  // namespace

void register_libcore_expat(rt::NativeRegistry& r) {
  const char* ep = "Lorg/apache/harmony/xml/ExpatParser;";
  // The callbacks are looked up by name on the Java parser's class at each call
  // (AOSP caches their jmethodID here); "" is the interned empty string.
  r.bind(ep, "staticInitialize", "(Ljava/lang/String;)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(ep, "initialize", "(Ljava/lang/String;Z)J", initialize);
  r.bind(ep, "appendBytes", "(J[BII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    append(rt, a.h(0), a.i64(1), region(rt, a.h(3), a.i32(4), a.i32(5), 1), false);
    return 0;
  });
  r.bind(ep, "appendChars", "(J[CII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    append(rt, a.h(0), a.i64(1), region(rt, a.h(3), a.i32(4), a.i32(5), 2), false);
    return 0;
  });
  // The string's UTF-16 code units in the host's order, which the Java side
  // declares as "UTF-16" (CHARACTER_ENCODING), as on a little-endian phone.
  r.bind(ep, "appendString", "(JLjava/lang/String;Z)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::u16string xml = a.str(3);
    std::vector<uint8_t> bytes(xml.size() * 2);
    std::memcpy(bytes.data(), xml.data(), bytes.size());
    append(rt, a.h(0), a.i64(1), std::move(bytes), a.z(4));
    return 0;
  });
  r.bind(ep, "createEntityParser", "(JLjava/lang/String;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string context = rt.string_utf8(a.h(2));
    auto parent = parser_of(rt, a.i64(0));
    XML_Parser entity = XML_ExternalEntityParserCreate(parent->parser, context.c_str(), nullptr);
    if (!entity) rt.throw_new("Ljava/lang/OutOfMemoryError;");
    auto p = std::make_shared<Parser>();
    p->parser = entity;
    p->context = parent->context;
    p->parent = parent;
    return rt::ret_long(parsers().add(std::move(p)));
  });
  // Both free the Expat parser (when no append still runs on it); release also
  // drops the context, freed with the last entity parser that shares it.
  auto release = [](Runtime&, int64_t pointer) { parsers().remove(pointer); };
  r.bind(ep, "releaseParser", "(J)V", [release](Runtime& rt, NativeArgs& a) -> uint64_t {
    release(rt, a.i64(0));
    return 0;
  });
  r.bind(ep, "release", "(J)V", [release](Runtime& rt, NativeArgs& a) -> uint64_t {
    release(rt, a.i64(1));
    return 0;
  });
  r.bind(ep, "line", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(XML_GetCurrentLineNumber(parser_of(rt, a.i64(0))->parser)));
  });
  r.bind(ep, "column", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(XML_GetCurrentColumnNumber(parser_of(rt, a.i64(0))->parser)));
  });
  r.bind(ep, "cloneAttributes", "(JI)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto source = attributes_of(rt, a.i64(0));
    int32_t count = a.i32(2);
    if (count < 0 || size_t(count) * 2 > source->strings.size()) rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;");
    auto copy = std::make_shared<AttributeSet>();
    copy->strings.assign(source->strings.begin(), source->strings.begin() + ptrdiff_t(count) * 2);
    return rt::ret_long(attribute_sets().add(std::move(copy)));
  });

  const char* ea = "Lorg/apache/harmony/xml/ExpatAttributes;";
  // The parser pointer only reached AOSP's interning cache: unused here.
  r.bind(ea, "getURI", "(JJI)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto set = attributes_of(rt, a.i64(2));
    return rt::ret_obj(intern(rt, ElementName(attribute(rt, *set, a.i32(4), 0)).uri.c_str()));
  });
  r.bind(ea, "getLocalName", "(JJI)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto set = attributes_of(rt, a.i64(2));
    return rt::ret_obj(intern(rt, ElementName(attribute(rt, *set, a.i32(4), 0)).local_name.c_str()));
  });
  r.bind(ea, "getQName", "(JJI)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto set = attributes_of(rt, a.i64(2));
    return rt::ret_obj(ElementName(attribute(rt, *set, a.i32(4), 0)).qname(rt));
  });
  r.bind(ea, "getValueByIndex", "(JI)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(value_by_index(rt, a.i64(0), a.i32(2)));
  });
  r.bind(ea, "getIndexForQName", "(JLjava/lang/String;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(index_for_qname(rt, a.i64(0), a.h(2)));
  });
  r.bind(ea, "getIndex", "(JLjava/lang/String;Ljava/lang/String;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(index_for_name(rt, a.i64(0), a.h(2), a.h(3)));
  });
  r.bind(ea, "getValueForQName", "(JLjava/lang/String;)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int32_t index = index_for_qname(rt, a.i64(0), a.h(2));
    return rt::ret_obj(index == -1 ? kNull : value_by_index(rt, a.i64(0), index));
  });
  r.bind(ea, "getValue", "(JLjava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           int32_t index = index_for_name(rt, a.i64(0), a.h(2), a.h(3));
           return rt::ret_obj(index == -1 ? kNull : value_by_index(rt, a.i64(0), index));
         });
  r.bind(ea, "freeAttributes", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    attribute_sets().remove(a.i64(1));
    return 0;
  });
}

}  // namespace aa::bridge
