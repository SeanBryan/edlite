// SPDX-License-Identifier: GPL-3.0-only

#include "Highlighting.h"

#include <cmath>
#include <initializer_list>
#include <vector>

#include <wx/filename.h>
#include <wx/font.h>
#include <wx/stc/stc.h>
#include <wx/tokenzr.h>

namespace edlite {
namespace {

using Role = ColorRole;

struct ColorGroup {
    Role role;
    std::initializer_list<int> styles;
};

using StyleMap = std::initializer_list<ColorGroup>;

constexpr StyleMap cppStyles = {
    {Role::Comment, {wxSTC_C_COMMENT, wxSTC_C_COMMENTLINE, wxSTC_C_COMMENTDOC,
                     wxSTC_C_COMMENTLINEDOC, wxSTC_C_COMMENTDOCKEYWORD,
                     wxSTC_C_PREPROCESSORCOMMENT, wxSTC_C_PREPROCESSORCOMMENTDOC}},
    {Role::Keyword, {wxSTC_C_WORD}},
    {Role::Type, {wxSTC_C_WORD2, wxSTC_C_GLOBALCLASS}},
    {Role::String, {wxSTC_C_STRING, wxSTC_C_CHARACTER, wxSTC_C_STRINGRAW,
                    wxSTC_C_VERBATIM, wxSTC_C_REGEX, wxSTC_C_HASHQUOTEDSTRING,
                    wxSTC_C_TRIPLEVERBATIM, wxSTC_C_ESCAPESEQUENCE}},
    {Role::UnterminatedString, {wxSTC_C_STRINGEOL}},
    {Role::Number, {wxSTC_C_NUMBER, wxSTC_C_USERLITERAL}},
    {Role::Operator, {wxSTC_C_OPERATOR}},
    {Role::Preprocessor, {wxSTC_C_PREPROCESSOR}},
    {Role::Error, {wxSTC_C_COMMENTDOCKEYWORDERROR}},
};

constexpr StyleMap pythonStyles = {
    {Role::Comment, {wxSTC_P_COMMENTLINE, wxSTC_P_COMMENTBLOCK}},
    {Role::Keyword, {wxSTC_P_WORD}},
    {Role::Type, {wxSTC_P_WORD2, wxSTC_P_CLASSNAME, wxSTC_P_DEFNAME}},
    {Role::String, {wxSTC_P_STRING, wxSTC_P_CHARACTER, wxSTC_P_TRIPLE, wxSTC_P_TRIPLEDOUBLE}},
#ifdef wxSTC_P_FSTRING
    {Role::String, {wxSTC_P_FSTRING, wxSTC_P_FCHARACTER, wxSTC_P_FTRIPLE, wxSTC_P_FTRIPLEDOUBLE}},
#endif
    {Role::UnterminatedString, {wxSTC_P_STRINGEOL}},
    {Role::Number, {wxSTC_P_NUMBER}},
    {Role::Operator, {wxSTC_P_OPERATOR}},
    {Role::Preprocessor, {wxSTC_P_DECORATOR}},
};

constexpr StyleMap markupStyles = {
    {Role::Comment, {wxSTC_H_COMMENT, wxSTC_H_XCCOMMENT, wxSTC_H_SGML_COMMENT,
                     wxSTC_HJ_COMMENT, wxSTC_HJ_COMMENTLINE, wxSTC_HJ_COMMENTDOC,
                     wxSTC_HPHP_COMMENT, wxSTC_HPHP_COMMENTLINE}},
    {Role::Keyword, {wxSTC_H_TAG, wxSTC_H_TAGEND, wxSTC_H_TAGUNKNOWN, wxSTC_HJ_KEYWORD,
                     wxSTC_HPHP_WORD}},
    {Role::Type, {wxSTC_H_ATTRIBUTE, wxSTC_H_ATTRIBUTEUNKNOWN, wxSTC_HPHP_VARIABLE,
                  wxSTC_HPHP_HSTRING_VARIABLE}},
    {Role::String, {wxSTC_H_DOUBLESTRING, wxSTC_H_SINGLESTRING, wxSTC_H_VALUE,
                    wxSTC_HJ_DOUBLESTRING, wxSTC_HJ_SINGLESTRING, wxSTC_HJ_REGEX,
                    wxSTC_HPHP_HSTRING, wxSTC_HPHP_SIMPLESTRING}},
    {Role::UnterminatedString, {wxSTC_HJ_STRINGEOL}},
    {Role::Number, {wxSTC_H_NUMBER, wxSTC_HJ_NUMBER, wxSTC_HPHP_NUMBER}},
    {Role::Operator, {wxSTC_H_ENTITY, wxSTC_HJ_SYMBOLS, wxSTC_HPHP_OPERATOR}},
    {Role::Preprocessor, {wxSTC_H_XMLSTART, wxSTC_H_XMLEND, wxSTC_H_QUESTION,
                          wxSTC_H_SGML_COMMAND}},
    {Role::Error, {wxSTC_H_SGML_ERROR}},
};

constexpr StyleMap propertiesStyles = {
    {Role::Comment, {wxSTC_PROPS_COMMENT}},
    {Role::Keyword, {wxSTC_PROPS_SECTION}},
    {Role::Type, {wxSTC_PROPS_KEY}},
    {Role::Operator, {wxSTC_PROPS_ASSIGNMENT}},
    {Role::String, {wxSTC_PROPS_DEFVAL}},
};

constexpr const char* javascriptKeywords =
    "abstract any as async await bigint boolean break case catch class const constructor "
    "continue debugger declare default delete do else enum export extends false finally for from "
    "function get if implements import in infer instanceof interface keyof let namespace never "
    "new null number object of package private protected public readonly return satisfies set "
    "static string super switch symbol this throw true try type typeof undefined unknown using "
    "var void while with yield";

// Scintilla takes space-separated keyword lists. The lexer defines the meaning
// and position of each list, such as keywords and standard VHDL operators.
struct LexerDefinition {
    Language language;
    const char* name;
    const char* extensions;  // lower-case words, separated by spaces
    int lexer;
    std::initializer_list<const char*> keywords;
    StyleMap colors;
};

constexpr LexerDefinition lexers[] = {
    {Language::Plain, "Plain text", "", wxSTC_LEX_NULL, {}, {}},
    {Language::Csv, "CSV", "csv", wxSTC_LEX_CONTAINER, {}, {}},
    {Language::Python, "Python", "py pyw pyi", wxSTC_LEX_PYTHON,
     {"False None True and as assert async await break class continue def del elif else except "
      "finally for from global if import in is lambda nonlocal not or pass raise return try "
      "while with yield",
      "bool bytes dict float int list object set str tuple type"},
     pythonStyles},
    {Language::Cpp, "C/C++", "c cc cp cpp cxx c++ h hh hpp hxx h++ inl ipp tpp ixx cppm mm",
     wxSTC_LEX_CPP,
     {"alignas alignof and and_eq asm auto bitand bitor break case catch class co_await co_return "
      "co_yield compl concept const consteval constexpr constinit const_cast continue decltype "
      "default delete do dynamic_cast else enum explicit export extern false for friend goto if "
      "inline mutable namespace new noexcept not not_eq nullptr operator or or_eq private "
      "protected public register reinterpret_cast requires restrict return sizeof static "
      "static_assert static_cast struct switch template this thread_local throw true try typedef "
      "typeid typename union using virtual volatile while xor xor_eq _Alignas _Alignof _Atomic "
      "_Generic _Noreturn _Static_assert _Thread_local",
      "bool char char8_t char16_t char32_t double float int long short signed unsigned void wchar_t"},
     cppStyles},
    {Language::Vhdl, "VHDL", "vhd vhdl vho vht", wxSTC_LEX_VHDL,
     {"abs access after alias all architecture array assert assume attribute begin block body "
      "buffer bus case component configuration constant context cover default disconnect downto "
      "else elsif end entity exit fairness file for force function generate generic group "
      "guarded if impure in inertial inout is label library linkage literal loop map new next "
      "null of on open others out package parameter port postponed procedure process property "
      "protected pure range record register reject release report restrict return select sequence "
      "severity shared signal strong subtype then to transport type unaffected units until use "
      "variable vmode vprop vunit wait when while with",
      "and mod nand nor not or rem rol ror sla sll sra srl xnor xor",
      "active ascending base delayed driving driving_value event high image instance_name "
      "last_active last_event last_value left leftof length low path_name pos pred quiet range "
      "reverse_range right rightof simple_name stable succ transaction val value",
      "falling_edge is_x now read readline resize rising_edge shift_left shift_right to_integer "
      "to_signed to_stdlogicvector to_unsigned write writeline",
      "ieee math_complex math_real numeric_bit numeric_std standard std std_logic_1164 textio work",
      "bit bit_vector boolean character delay_length file_open_kind file_open_status integer "
      "line natural positive real severity_level signed std_logic std_logic_vector std_ulogic "
      "std_ulogic_vector string text time unsigned"},
     {{Role::Comment, {wxSTC_VHDL_COMMENT, wxSTC_VHDL_COMMENTLINEBANG, wxSTC_VHDL_BLOCK_COMMENT}},
      {Role::Keyword, {wxSTC_VHDL_KEYWORD, wxSTC_VHDL_STDFUNCTION}},
      {Role::Number, {wxSTC_VHDL_NUMBER}},
      {Role::String, {wxSTC_VHDL_STRING}},
      {Role::UnterminatedString, {wxSTC_VHDL_STRINGEOL}},
      {Role::Type, {wxSTC_VHDL_STDTYPE}},
      {Role::Operator, {wxSTC_VHDL_OPERATOR, wxSTC_VHDL_STDOPERATOR}},
      {Role::Preprocessor, {wxSTC_VHDL_STDPACKAGE, wxSTC_VHDL_ATTRIBUTE}}}},
    {Language::Matlab, "MATLAB", "m", wxSTC_LEX_MATLAB,
     {"arguments break case catch classdef continue else elseif end enumeration events for "
      "function global if methods otherwise parfor persistent properties return spmd switch try while"},
     {{Role::Comment, {wxSTC_MATLAB_COMMENT}},
      {Role::Keyword, {wxSTC_MATLAB_KEYWORD}},
      {Role::String, {wxSTC_MATLAB_STRING, wxSTC_MATLAB_DOUBLEQUOTESTRING}},
      {Role::Number, {wxSTC_MATLAB_NUMBER}},
      {Role::Operator, {wxSTC_MATLAB_OPERATOR}},
      {Role::SystemCommand, {wxSTC_MATLAB_COMMAND}}}},
    {Language::Java, "Java", "java", wxSTC_LEX_CPP,
     {"abstract assert break case catch class const continue default do else enum extends final "
      "finally for goto if implements import instanceof interface native new null package "
      "permits private protected public record return sealed static strictfp super switch "
      "synchronized this throw throws transient try var volatile while yield",
      "boolean byte char double float int long short void"},
     cppStyles},
    {Language::JavaScript, "JavaScript / TypeScript", "js jsx mjs cjs ts tsx mts cts",
     wxSTC_LEX_CPP, {javascriptKeywords}, cppStyles},
    {Language::CSharp, "C#", "cs", wxSTC_LEX_CPP,
     {"abstract as async await base break case catch checked class const continue default delegate "
      "do else enum event explicit extern false finally fixed for foreach get goto if implicit "
      "in interface internal is lock namespace new null operator out override params private "
      "protected public readonly record ref return sealed set sizeof stackalloc static struct "
      "switch this throw true try typeof unchecked unsafe using virtual volatile where while yield",
      "bool byte char decimal double dynamic float int long nint nuint object sbyte short string "
      "uint ulong ushort var void"},
     cppStyles},
    {Language::Go, "Go", "go", wxSTC_LEX_CPP,
     {"break case chan const continue default defer else fallthrough for func go goto if import "
      "interface map package range return select struct switch type var",
      "any bool byte comparable complex64 complex128 error float32 float64 int int8 int16 int32 "
      "int64 rune string uint uint8 uint16 uint32 uint64 uintptr"},
     cppStyles},
    {Language::Rust, "Rust", "rs", wxSTC_LEX_RUST,
     {"as async await break const continue crate dyn else enum extern false fn for if impl in "
      "let loop match mod move mut pub ref return self Self static struct super trait true "
      "type unsafe use where while",
      "bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 u64 u128 usize"},
     {{Role::Comment, {wxSTC_RUST_COMMENTBLOCK, wxSTC_RUST_COMMENTBLOCKDOC,
                       wxSTC_RUST_COMMENTLINE, wxSTC_RUST_COMMENTLINEDOC}},
      {Role::Keyword, {wxSTC_RUST_WORD}},
      {Role::Type, {wxSTC_RUST_WORD2, wxSTC_RUST_LIFETIME}},
      {Role::String, {wxSTC_RUST_STRING, wxSTC_RUST_STRINGR, wxSTC_RUST_CHARACTER,
                      wxSTC_RUST_BYTESTRING, wxSTC_RUST_BYTESTRINGR, wxSTC_RUST_BYTECHARACTER}},
      {Role::Number, {wxSTC_RUST_NUMBER}},
      {Role::Operator, {wxSTC_RUST_OPERATOR}},
      {Role::Preprocessor, {wxSTC_RUST_MACRO}},
      {Role::Error, {wxSTC_RUST_LEXERROR}}}},
    {Language::Swift, "Swift", "swift", wxSTC_LEX_CPP,
     {"actor any as associatedtype async await break case catch class continue defer deinit do "
      "else enum extension fallthrough false fileprivate for func guard if import in init "
      "inout internal is let nil nonisolated open operator package private protocol public "
      "repeat rethrows return self Self some static struct subscript super switch throw throws "
      "true try typealias var where while",
      "Any Array Bool Character Dictionary Double Float Int Int8 Int16 Int32 Int64 Optional "
      "Set String UInt UInt8 UInt16 UInt32 UInt64 Void"},
     cppStyles},
    {Language::Kotlin, "Kotlin", "kt kts", wxSTC_LEX_CPP,
     {"abstract annotation as break by catch class companion const constructor continue data "
      "do else enum false finally for fun if import in init inline interface internal is "
      "lateinit null object open operator out override package private protected public return "
      "sealed super suspend this throw true try typealias val var when where while",
      "Any Boolean Byte Char Double Float Int Long Nothing Short String Unit"},
     cppStyles},
    {Language::Dart, "Dart", "dart", wxSTC_LEX_CPP,
     {"abstract as assert async await base break case catch class const continue covariant "
      "default defer deferred do dynamic else enum export extends extension external factory "
      "false final finally for get hide if implements import in interface is late library "
      "mixin new null on part required rethrow return sealed set show static super switch this "
      "throw true try typedef var void when while with yield",
      "bool double int List Map Never num Object Record Set String"},
     cppStyles},
    {Language::Ruby, "Ruby", "rb rake gemspec", wxSTC_LEX_RUBY,
     {"BEGIN END alias and begin break case class def defined do else elsif end ensure false "
      "for if in module next nil not or redo rescue retry return self super then true undef "
      "unless until when while yield"},
     {{Role::Comment, {wxSTC_RB_COMMENTLINE, wxSTC_RB_POD}},
      {Role::Keyword, {wxSTC_RB_WORD}},
      {Role::Type, {wxSTC_RB_CLASSNAME, wxSTC_RB_MODULE_NAME, wxSTC_RB_DEFNAME}},
      {Role::String, {wxSTC_RB_STRING, wxSTC_RB_CHARACTER, wxSTC_RB_REGEX, wxSTC_RB_STRING_Q,
                      wxSTC_RB_STRING_QQ, wxSTC_RB_STRING_QR, wxSTC_RB_STRING_QW,
                      wxSTC_RB_HERE_Q, wxSTC_RB_HERE_QQ, wxSTC_RB_HERE_QX}},
      {Role::Number, {wxSTC_RB_NUMBER}},
      {Role::Operator, {wxSTC_RB_OPERATOR, wxSTC_RB_SYMBOL}},
      {Role::SystemCommand, {wxSTC_RB_BACKTICKS, wxSTC_RB_STRING_QX}},
      {Role::Error, {wxSTC_RB_ERROR}}}},
    {Language::Perl, "Perl", "pl pm t", wxSTC_LEX_PERL,
     {"BEGIN END and cmp continue do else elsif eq for foreach ge given goto grep gt if last "
      "le local lt map my ne next no not or our package print redo require return say sort "
      "state sub unless until use when while xor"},
     {{Role::Comment, {wxSTC_PL_COMMENTLINE, wxSTC_PL_POD, wxSTC_PL_POD_VERB}},
      {Role::Keyword, {wxSTC_PL_WORD}},
      {Role::Type, {wxSTC_PL_SCALAR, wxSTC_PL_ARRAY, wxSTC_PL_HASH}},
      {Role::String, {wxSTC_PL_STRING, wxSTC_PL_CHARACTER, wxSTC_PL_STRING_Q,
                      wxSTC_PL_STRING_QQ, wxSTC_PL_STRING_QR, wxSTC_PL_STRING_QW,
                      wxSTC_PL_REGEX, wxSTC_PL_HERE_Q, wxSTC_PL_HERE_QQ, wxSTC_PL_REGSUBST}},
      {Role::Number, {wxSTC_PL_NUMBER}},
      {Role::Operator, {wxSTC_PL_OPERATOR, wxSTC_PL_PUNCTUATION}},
      {Role::SystemCommand, {wxSTC_PL_BACKTICKS, wxSTC_PL_STRING_QX, wxSTC_PL_HERE_QX}},
      {Role::Error, {wxSTC_PL_ERROR}}}},
    {Language::R, "R", "r rprofile", wxSTC_LEX_R,
     {"break else FALSE for function if Inf NA NaN next NULL repeat TRUE while",
      "array as.character as.double as.integer c cat data.frame library list matrix print "
      "require stop summary warning"},
     {{Role::Comment, {wxSTC_R_COMMENT}},
      {Role::Keyword, {wxSTC_R_KWORD, wxSTC_R_BASEKWORD}},
      {Role::String, {wxSTC_R_STRING, wxSTC_R_STRING2}},
      {Role::Number, {wxSTC_R_NUMBER}},
      {Role::Operator, {wxSTC_R_OPERATOR, wxSTC_R_INFIX}},
      {Role::Error, {wxSTC_R_INFIXEOL}}}},
    {Language::Julia, "Julia", "jl", wxSTC_LEX_PYTHON,
     {"abstract baremodule begin break catch const continue do else elseif end export false "
      "finally for function global if import in let local macro module mutable primitive quote "
      "return struct true try type using where while"},
     pythonStyles},
    {Language::Lua, "Lua", "lua", wxSTC_LEX_LUA,
     {"and break do else elseif end false for function goto if in local nil not or repeat "
      "return then true until while",
      "assert collectgarbage dofile error getmetatable ipairs load loadfile next pairs pcall "
      "print rawequal rawget rawset require select setmetatable tonumber tostring type xpcall"},
     {{Role::Comment, {wxSTC_LUA_COMMENT, wxSTC_LUA_COMMENTLINE, wxSTC_LUA_COMMENTDOC}},
      {Role::Keyword, {wxSTC_LUA_WORD, wxSTC_LUA_WORD2}},
      {Role::String, {wxSTC_LUA_STRING, wxSTC_LUA_CHARACTER, wxSTC_LUA_LITERALSTRING}},
      {Role::UnterminatedString, {wxSTC_LUA_STRINGEOL}},
      {Role::Number, {wxSTC_LUA_NUMBER}},
      {Role::Operator, {wxSTC_LUA_OPERATOR}},
      {Role::Preprocessor, {wxSTC_LUA_PREPROCESSOR}}}},
    {Language::Bash, "Shell", "sh bash zsh ksh bashrc zshrc zshenv profile", wxSTC_LEX_BASH,
     {"alias bg break builtin case cd command continue declare do done echo elif else esac "
      "eval exec exit export fc fg fi for function getopts if in jobs local printf pwd read "
      "readonly return select set shift shopt source test then time trap type typeset ulimit "
      "umask unalias unset until wait while"},
     {{Role::Comment, {wxSTC_SH_COMMENTLINE}},
      {Role::Keyword, {wxSTC_SH_WORD}},
      {Role::String, {wxSTC_SH_STRING, wxSTC_SH_CHARACTER, wxSTC_SH_HERE_DELIM, wxSTC_SH_HERE_Q}},
      {Role::Number, {wxSTC_SH_NUMBER}},
      {Role::Operator, {wxSTC_SH_OPERATOR}},
      {Role::Type, {wxSTC_SH_SCALAR, wxSTC_SH_PARAM}},
      {Role::SystemCommand, {wxSTC_SH_BACKTICKS}},
      {Role::Error, {wxSTC_SH_ERROR}}}},
    {Language::Batch, "Batch", "bat cmd", wxSTC_LEX_BATCH,
     {"call cd chdir cls color copy date del dir echo else endlocal erase exist exit for goto "
      "if md mkdir move not path pause popd prompt pushd rd rem ren rename rmdir set setlocal "
      "shift start time title type ver verify vol"},
     {{Role::Comment, {wxSTC_BAT_COMMENT}},
      {Role::Keyword, {wxSTC_BAT_WORD, wxSTC_BAT_LABEL}},
      {Role::Operator, {wxSTC_BAT_OPERATOR}},
      {Role::Type, {wxSTC_BAT_IDENTIFIER}},
      {Role::SystemCommand, {wxSTC_BAT_COMMAND}}}},
    {Language::PowerShell, "PowerShell", "ps1 psm1 psd1", wxSTC_LEX_POWERSHELL,
     {"begin break catch class continue data do dynamicparam else elseif end enum exit filter "
      "finally for foreach function if in param process return switch throw trap try until "
      "using while workflow",
      "get-command get-content get-help get-item get-location get-member get-process "
      "select-object set-content set-location where-object write-error write-host write-output"},
     {{Role::Comment, {wxSTC_POWERSHELL_COMMENT, wxSTC_POWERSHELL_COMMENTSTREAM,
                       wxSTC_POWERSHELL_COMMENTDOCKEYWORD}},
      {Role::Keyword, {wxSTC_POWERSHELL_KEYWORD, wxSTC_POWERSHELL_CMDLET}},
      {Role::String, {wxSTC_POWERSHELL_STRING, wxSTC_POWERSHELL_CHARACTER,
                      wxSTC_POWERSHELL_HERE_STRING, wxSTC_POWERSHELL_HERE_CHARACTER}},
      {Role::Number, {wxSTC_POWERSHELL_NUMBER}},
      {Role::Operator, {wxSTC_POWERSHELL_OPERATOR}},
      {Role::Type, {wxSTC_POWERSHELL_VARIABLE}}}},
    {Language::Sql, "SQL", "sql", wxSTC_LEX_SQL,
     {"add all alter and any as asc begin between by case check column commit constraint "
      "create cross database default delete desc distinct drop else end exists foreign from "
      "full grant group having in index inner insert intersect into is join left like limit "
      "natural not null offset on or order outer primary references returning revoke right "
      "rollback schema select set table then truncate union unique update using values view "
      "when where with"},
     {{Role::Comment, {wxSTC_SQL_COMMENT, wxSTC_SQL_COMMENTLINE, wxSTC_SQL_COMMENTDOC,
                       wxSTC_SQL_COMMENTLINEDOC, wxSTC_SQL_COMMENTDOCKEYWORD}},
      {Role::Keyword, {wxSTC_SQL_WORD, wxSTC_SQL_WORD2}},
      {Role::String, {wxSTC_SQL_STRING, wxSTC_SQL_CHARACTER}},
      {Role::Type, {wxSTC_SQL_QUOTEDIDENTIFIER}},
      {Role::Number, {wxSTC_SQL_NUMBER}},
      {Role::Operator, {wxSTC_SQL_OPERATOR, wxSTC_SQL_QOPERATOR}},
      {Role::Error, {wxSTC_SQL_COMMENTDOCKEYWORDERROR}}}},
    {Language::Html, "HTML", "htm html xhtml", wxSTC_LEX_HTML,
     {"", javascriptKeywords}, markupStyles},
    {Language::Xml, "XML", "xml svg xsd xsl xslt rss atom plist", wxSTC_LEX_XML, {}, markupStyles},
    {Language::Php, "PHP", "php php3 php4 php5 phtml", wxSTC_LEX_HTML,
     {"", javascriptKeywords, "", "",
      "abstract array as break case catch class clone const continue declare default do echo "
      "else elseif empty endfor endforeach endif endswitch endwhile enum extends false final "
      "finally fn for foreach function global if implements include include_once instanceof "
      "interface isset list match namespace new null print private protected public readonly "
      "require require_once return static switch throw trait true try unset use var while yield"},
     markupStyles},
    {Language::Css, "CSS", "css scss sass less", wxSTC_LEX_CSS,
     {"align-items animation aspect-ratio background background-color border border-radius "
      "box-shadow color content cursor display fill flex flex-direction font font-family "
      "font-size font-weight gap grid grid-template-columns height inset justify-content left "
      "letter-spacing line-height margin max-height max-width min-height min-width opacity "
      "order outline overflow padding position right stroke text-align text-decoration "
      "text-transform top transform transition visibility white-space width z-index"},
     {{Role::Comment, {wxSTC_CSS_COMMENT}},
      {Role::Keyword, {wxSTC_CSS_TAG, wxSTC_CSS_MEDIA, wxSTC_CSS_IMPORTANT}},
      {Role::Type, {wxSTC_CSS_CLASS, wxSTC_CSS_ID, wxSTC_CSS_ATTRIBUTE, wxSTC_CSS_IDENTIFIER,
                    wxSTC_CSS_IDENTIFIER2, wxSTC_CSS_IDENTIFIER3}},
      {Role::String, {wxSTC_CSS_DOUBLESTRING, wxSTC_CSS_SINGLESTRING, wxSTC_CSS_VALUE}},
      {Role::Operator, {wxSTC_CSS_OPERATOR}},
      {Role::Preprocessor, {wxSTC_CSS_DIRECTIVE, wxSTC_CSS_VARIABLE}}}},
    {Language::Json, "JSON", "json jsonc geojson ipynb", wxSTC_LEX_JSON, {"true false null"},
     {{Role::Comment, {wxSTC_JSON_LINECOMMENT, wxSTC_JSON_BLOCKCOMMENT}},
      {Role::Keyword, {wxSTC_JSON_KEYWORD, wxSTC_JSON_LDKEYWORD}},
      {Role::Type, {wxSTC_JSON_PROPERTYNAME}},
      {Role::String, {wxSTC_JSON_STRING, wxSTC_JSON_ESCAPESEQUENCE, wxSTC_JSON_URI}},
      {Role::Number, {wxSTC_JSON_NUMBER}},
      {Role::Operator, {wxSTC_JSON_OPERATOR}},
      {Role::UnterminatedString, {wxSTC_JSON_STRINGEOL}},
      {Role::Error, {wxSTC_JSON_ERROR}}}},
    {Language::Yaml, "YAML", "yaml yml", wxSTC_LEX_YAML, {"false null true"},
     {{Role::Comment, {wxSTC_YAML_COMMENT}},
      {Role::Keyword, {wxSTC_YAML_KEYWORD, wxSTC_YAML_DOCUMENT}},
      {Role::Type, {wxSTC_YAML_IDENTIFIER, wxSTC_YAML_REFERENCE}},
      {Role::Number, {wxSTC_YAML_NUMBER}},
      {Role::Operator, {wxSTC_YAML_OPERATOR}},
      {Role::Error, {wxSTC_YAML_ERROR}}}},
    {Language::Toml, "TOML", "toml", wxSTC_LEX_PROPERTIES, {}, propertiesStyles},
    {Language::Ini, "INI / properties", "ini cfg conf properties editorconfig desktop",
     wxSTC_LEX_PROPERTIES, {}, propertiesStyles},
    {Language::Markdown, "Markdown", "md markdown mdown mkd", wxSTC_LEX_MARKDOWN, {},
     {{Role::Keyword, {wxSTC_MARKDOWN_HEADER1, wxSTC_MARKDOWN_HEADER2, wxSTC_MARKDOWN_HEADER3,
                       wxSTC_MARKDOWN_HEADER4, wxSTC_MARKDOWN_HEADER5, wxSTC_MARKDOWN_HEADER6}},
      {Role::String, {wxSTC_MARKDOWN_CODE, wxSTC_MARKDOWN_CODE2, wxSTC_MARKDOWN_CODEBK,
                      wxSTC_MARKDOWN_BLOCKQUOTE}},
      {Role::Type, {wxSTC_MARKDOWN_LINK, wxSTC_MARKDOWN_STRONG1, wxSTC_MARKDOWN_STRONG2,
                    wxSTC_MARKDOWN_EM1, wxSTC_MARKDOWN_EM2}},
      {Role::Operator, {wxSTC_MARKDOWN_HRULE, wxSTC_MARKDOWN_OLIST_ITEM,
                        wxSTC_MARKDOWN_ULIST_ITEM}}}},
    {Language::Latex, "LaTeX", "tex sty cls", wxSTC_LEX_LATEX, {},
     {{Role::Comment, {wxSTC_L_COMMENT, wxSTC_L_COMMENT2}},
      {Role::Keyword, {wxSTC_L_COMMAND, wxSTC_L_SHORTCMD}},
      {Role::String, {wxSTC_L_VERBATIM}},
      {Role::Type, {wxSTC_L_TAG, wxSTC_L_TAG2, wxSTC_L_CMDOPT}},
      {Role::Operator, {wxSTC_L_SPECIAL, wxSTC_L_MATH, wxSTC_L_MATH2}},
      {Role::Error, {wxSTC_L_ERROR}}}},
    {Language::Make, "Make", "mk mak", wxSTC_LEX_MAKEFILE, {},
     {{Role::Comment, {wxSTC_MAKE_COMMENT}},
      {Role::Keyword, {wxSTC_MAKE_TARGET}},
      {Role::Type, {wxSTC_MAKE_IDENTIFIER}},
      {Role::Operator, {wxSTC_MAKE_OPERATOR}},
      {Role::Preprocessor, {wxSTC_MAKE_PREPROCESSOR}},
      {Role::Error, {wxSTC_MAKE_IDEOL}}}},
    {Language::CMake, "CMake", "cmake", wxSTC_LEX_CMAKE,
     {"add_custom_command add_custom_target add_definitions add_executable add_library "
      "add_subdirectory cmake_minimum_required configure_file enable_testing execute_process "
      "file find_package include include_directories install list message option project set "
      "set_target_properties string target_compile_definitions target_compile_features "
      "target_compile_options target_include_directories target_link_libraries"},
     {{Role::Comment, {wxSTC_CMAKE_COMMENT}},
      {Role::Keyword, {wxSTC_CMAKE_COMMANDS, wxSTC_CMAKE_IFDEFINEDEF, wxSTC_CMAKE_WHILEDEF,
                       wxSTC_CMAKE_FOREACHDEF, wxSTC_CMAKE_MACRODEF}},
      {Role::String, {wxSTC_CMAKE_STRINGDQ, wxSTC_CMAKE_STRINGLQ, wxSTC_CMAKE_STRINGRQ}},
      {Role::Type, {wxSTC_CMAKE_STRINGVAR, wxSTC_CMAKE_VARIABLE}},
      {Role::Number, {wxSTC_CMAKE_NUMBER}}}},
    {Language::Fortran, "Fortran", "f for f77 f90 f95 f03 f08 ftn", wxSTC_LEX_FORTRAN,
     {"allocate allocatable associate backspace block call case close common contains continue "
      "cycle data deallocate dimension do else elseif end enddo endif entry equivalence exit "
      "external format function goto if implicit in include inquire intent interface intrinsic "
      "module namelist none only open optional out parameter pause pointer print private "
      "program public pure read recursive result return rewind save select stop submodule "
      "subroutine then use value where while write",
      "character complex double integer kind len logical precision real type"},
     {{Role::Comment, {wxSTC_F_COMMENT}},
      {Role::Keyword, {wxSTC_F_WORD}},
      {Role::Type, {wxSTC_F_WORD2, wxSTC_F_WORD3}},
      {Role::String, {wxSTC_F_STRING1, wxSTC_F_STRING2}},
      {Role::UnterminatedString, {wxSTC_F_STRINGEOL}},
      {Role::Number, {wxSTC_F_NUMBER, wxSTC_F_LABEL}},
      {Role::Operator, {wxSTC_F_OPERATOR, wxSTC_F_OPERATOR2, wxSTC_F_CONTINUATION}},
      {Role::Preprocessor, {wxSTC_F_PREPROCESSOR}}}},
    {Language::Verilog, "Verilog / SystemVerilog", "v vh sv svh", wxSTC_LEX_VERILOG,
     {"always always_comb always_ff always_latch and assign automatic begin buf case casex "
      "casez class clocking deassign default disable do else end endcase endclass endfunction "
      "endgenerate endinterface endmodule endpackage endtask enum event for force forever "
      "fork function generate genvar if import initial inout input interface join localparam "
      "logic module negedge or output package parameter posedge program reg release repeat "
      "return signed struct task time typedef union unsigned wait while wire",
      "bit byte int integer logic longint real realtime reg shortint string time wire"},
     {{Role::Comment, {wxSTC_V_COMMENT, wxSTC_V_COMMENTLINE, wxSTC_V_COMMENTLINEBANG,
                       wxSTC_V_COMMENT_WORD}},
      {Role::Keyword, {wxSTC_V_WORD, wxSTC_V_INOUT, wxSTC_V_INPUT, wxSTC_V_OUTPUT}},
      {Role::Type, {wxSTC_V_WORD2}},
      {Role::String, {wxSTC_V_STRING}},
      {Role::UnterminatedString, {wxSTC_V_STRINGEOL}},
      {Role::Number, {wxSTC_V_NUMBER}},
      {Role::Operator, {wxSTC_V_OPERATOR}},
      {Role::Preprocessor, {wxSTC_V_PREPROCESSOR}}}},
    {Language::Assembly, "Assembly", "asm s nasm inc", wxSTC_LEX_ASM,
     {"adc add and call cmp dec div idiv imul inc ja jae jb jbe je jg jge jl jle jmp jne "
      "lea mov movsx movzx mul neg nop not or pop push ret sal sar shl shr sub test xor",
      "",
      "al ah ax bl bh bx cl ch cx dl dh dx eax ebx ecx edx esi edi esp ebp rax rbx rcx rdx "
      "rsi rdi rsp rbp r8 r9 r10 r11 r12 r13 r14 r15 rip",
      "align bits db dd dq dw equ extern global section segment"},
     {{Role::Comment, {wxSTC_ASM_COMMENT, wxSTC_ASM_COMMENTBLOCK, wxSTC_ASM_COMMENTDIRECTIVE}},
      {Role::Keyword, {wxSTC_ASM_CPUINSTRUCTION, wxSTC_ASM_MATHINSTRUCTION,
                       wxSTC_ASM_EXTINSTRUCTION}},
      {Role::Type, {wxSTC_ASM_REGISTER}},
      {Role::String, {wxSTC_ASM_STRING, wxSTC_ASM_CHARACTER}},
      {Role::UnterminatedString, {wxSTC_ASM_STRINGEOL}},
      {Role::Number, {wxSTC_ASM_NUMBER}},
      {Role::Operator, {wxSTC_ASM_OPERATOR}},
      {Role::Preprocessor, {wxSTC_ASM_DIRECTIVE, wxSTC_ASM_DIRECTIVEOPERAND}}}},
    {Language::Tcl, "Tcl", "tcl tk xdc sdc", wxSTC_LEX_TCL,
     {"after append array break catch concat continue dict elseif else error eval expr for "
      "foreach global if incr info join lappend lassign lindex list llength lsearch namespace "
      "package proc puts rename return set source string switch throw try unset uplevel "
      "upvar variable while"},
     {{Role::Comment, {wxSTC_TCL_COMMENT, wxSTC_TCL_COMMENTLINE,
                       wxSTC_TCL_COMMENT_BOX, wxSTC_TCL_BLOCK_COMMENT}},
      {Role::Keyword, {wxSTC_TCL_WORD, wxSTC_TCL_WORD_IN_QUOTE}},
      {Role::String, {wxSTC_TCL_IN_QUOTE}},
      {Role::Number, {wxSTC_TCL_NUMBER}},
      {Role::Operator, {wxSTC_TCL_OPERATOR}},
      {Role::Type, {wxSTC_TCL_SUBSTITUTION, wxSTC_TCL_SUB_BRACE}}}},
    {Language::VisualBasic, "Visual Basic", "vb bas frm vbs", wxSTC_LEX_VB,
     {"addhandler and andalso as boolean byref byte byval call case catch class const continue "
      "decimal dim do double each else elseif end enum event exit false finally for friend "
      "function get gosub goto handles if implements imports in inherits integer interface is "
      "let loop me mod module mybase namespace new next not nothing object on optional or "
      "orelse private property protected public redim return select set shared single string "
      "structure sub then throw to true try until using variant when while with withevents xor"},
     {{Role::Comment, {wxSTC_B_COMMENT, wxSTC_B_COMMENTBLOCK, wxSTC_B_DOCLINE}},
      {Role::Keyword, {wxSTC_B_KEYWORD, wxSTC_B_KEYWORD2}},
      {Role::String, {wxSTC_B_STRING}},
      {Role::Number, {wxSTC_B_NUMBER, wxSTC_B_BINNUMBER, wxSTC_B_HEXNUMBER, wxSTC_B_DATE}},
      {Role::Operator, {wxSTC_B_OPERATOR}},
      {Role::Preprocessor, {wxSTC_B_PREPROCESSOR}},
      {Role::UnterminatedString, {wxSTC_B_STRINGEOL}},
      {Role::Error, {wxSTC_B_ERROR}}}},
    {Language::Haskell, "Haskell", "hs lhs", wxSTC_LEX_HASKELL,
     {"as case class data default deriving do else family forall foreign hiding if import in "
      "infix infixl infixr instance let mdo module newtype of qualified then type where"},
     {{Role::Comment, {wxSTC_HA_COMMENTLINE, wxSTC_HA_COMMENTBLOCK,
                       wxSTC_HA_COMMENTBLOCK2, wxSTC_HA_COMMENTBLOCK3}},
      {Role::Keyword, {wxSTC_HA_KEYWORD, wxSTC_HA_IMPORT, wxSTC_HA_MODULE}},
      {Role::Type, {wxSTC_HA_CAPITAL, wxSTC_HA_CLASS, wxSTC_HA_DATA, wxSTC_HA_INSTANCE}},
      {Role::String, {wxSTC_HA_STRING, wxSTC_HA_CHARACTER}},
      {Role::Number, {wxSTC_HA_NUMBER}},
      {Role::Operator, {wxSTC_HA_OPERATOR, wxSTC_HA_RESERVED_OPERATOR}},
      {Role::Preprocessor, {wxSTC_HA_PRAGMA, wxSTC_HA_PREPROCESSOR}},
      {Role::UnterminatedString, {wxSTC_HA_STRINGEOL}}}},
    {Language::Pascal, "Pascal", "pas pp dpr", wxSTC_LEX_PASCAL,
     {"and array as asm begin case class const constructor destructor div do downto else end "
      "except exports file finalization finally for function goto if implementation in "
      "inherited initialization interface is label library mod nil not object of on or packed "
      "procedure program property raise record repeat set shl shr string then to try type "
      "unit until uses var while with xor"},
     {{Role::Comment, {wxSTC_PAS_COMMENT, wxSTC_PAS_COMMENT2, wxSTC_PAS_COMMENTLINE}},
      {Role::Keyword, {wxSTC_PAS_WORD}},
      {Role::String, {wxSTC_PAS_STRING, wxSTC_PAS_CHARACTER}},
      {Role::Number, {wxSTC_PAS_NUMBER, wxSTC_PAS_HEXNUMBER}},
      {Role::Operator, {wxSTC_PAS_OPERATOR}},
      {Role::Preprocessor, {wxSTC_PAS_PREPROCESSOR, wxSTC_PAS_PREPROCESSOR2}},
      {Role::UnterminatedString, {wxSTC_PAS_STRINGEOL}}}},
    {Language::Diff, "Diff", "diff patch", wxSTC_LEX_DIFF, {},
     {{Role::Comment, {wxSTC_DIFF_COMMENT, wxSTC_DIFF_ADDED}},
      {Role::Keyword, {wxSTC_DIFF_HEADER, wxSTC_DIFF_COMMAND, wxSTC_DIFF_POSITION}},
      {Role::Preprocessor, {wxSTC_DIFF_CHANGED}},
      {Role::Error, {wxSTC_DIFF_DELETED}}}},
};

const LexerDefinition& Definition(Language language)
{
    for (const auto& lexer : lexers) {
        if (lexer.language == language)
            return lexer;
    }
    return lexers[0];
}

constexpr int csvFirstStyle = 1;
constexpr int csvColorCount = 6;
constexpr int csvQuotedState = csvColorCount;
constexpr int csvCachedState = 0x4000;
constexpr int csvPropagationBytes = 64 * 1024;

const wxColour& Color(const Palette& palette, Role role)
{
    return palette[static_cast<std::size_t>(role)];
}

Language ShebangLanguage(const wxString& firstLine)
{
    if (!firstLine.StartsWith("#!"))
        return Language::Plain;
    wxStringTokenizer tokens(firstLine.Mid(2, 256), " \t\r\n");
    if (!tokens.HasMoreTokens())
        return Language::Plain;
    wxString name = tokens.GetNextToken().AfterLast('/');
    if (name == "env") {
        while (tokens.HasMoreTokens()) {
            name = tokens.GetNextToken();
            if (!name.StartsWith("-") && !name.Contains("="))
                break;
        }
        name = name.AfterLast('/');
    }

    const auto isInterpreter = [&name](const wxString& base) {
        if (!name.StartsWith(base))
            return false;
        for (const auto ch : name.Mid(base.length())) {
            if ((ch < '0' || ch > '9') && ch != '.')
                return false;
        }
        return true;
    };
    if (isInterpreter("python") || isInterpreter("pypy"))
        return Language::Python;
    if (name == "sh" || name == "bash" || name == "dash" || name == "zsh" || name == "ksh")
        return Language::Bash;
    if (name == "node" || name == "nodejs")
        return Language::JavaScript;
    if (isInterpreter("perl"))
        return Language::Perl;
    if (isInterpreter("ruby"))
        return Language::Ruby;
    if (isInterpreter("php"))
        return Language::Php;
    if (isInterpreter("lua"))
        return Language::Lua;
    if (name == "pwsh")
        return Language::PowerShell;
    if (name == "Rscript")
        return Language::R;
    if (name == "julia")
        return Language::Julia;
    if (name == "octave" || name == "octave-cli")
        return Language::Matlab;
    if (isInterpreter("tclsh") || isInterpreter("wish"))
        return Language::Tcl;
    return Language::Plain;
}

}  // namespace

Language DetectLanguage(const wxString& path, const wxString& firstLine)
{
    const wxFileName file(path);
    const wxString name = file.GetFullName().Lower();
    if (name == "cmakelists.txt")
        return Language::CMake;
    if (name == "makefile" || name == "gnumakefile")
        return Language::Make;
    if (name == "rakefile" || name == "gemfile")
        return Language::Ruby;

    // Treat dotfiles such as .bashrc as names with an extension.
    const wxString extension = file.GetExt().empty() && name.StartsWith(".")
        ? name.Mid(1) : file.GetExt().Lower();
    if (!extension.empty()) {
        for (const auto& lexer : lexers) {
            const wxString extensions = " " + wxString::FromAscii(lexer.extensions) + " ";
            if (extensions.Contains(" " + extension + " "))
                return lexer.language;
        }
    }
    return ShebangLanguage(firstLine);
}

wxString LanguageName(Language language)
{
    return wxString::FromAscii(Definition(language).name);
}

std::vector<Language> SupportedLanguages()
{
    std::vector<Language> languages;
    for (const auto& lexer : lexers)
        languages.push_back(lexer.language);
    return languages;
}

std::array<bool, 256> CommentStyles(Language language)
{
    std::array<bool, 256> styles{};
    // Diff uses the comment color for added lines, which can contain any text.
    if (language == Language::Diff)
        return styles;
    for (const auto& group : Definition(language).colors) {
        if (group.role == Role::Comment) {
            for (const int style : group.styles) {
                if (style >= 0 && static_cast<std::size_t>(style) < styles.size())
                    styles[style] = true;
            }
        }
    }
    return styles;
}

Palette DefaultPalette()
{
    // The MathWorks documentation publishes the RGB values for the light theme.
    // Plain text, numbers, operators and identifiers start in black.
    // https://www.mathworks.com/help/matlab/ref/matlab.colors-settings.html
    return {
        wxColour(0, 0, 0),       // Text
        wxColour(255, 255, 255), // Background
        wxColour(2, 128, 9),     // Comment
        wxColour(14, 0, 255),    // Keyword
        wxColour(170, 4, 249),   // String
        wxColour(0, 0, 0),       // Number
        wxColour(0, 0, 0),       // Operator
        wxColour(0, 0, 0),       // Type
        wxColour(178, 140, 0),   // Preprocessor
        wxColour(255, 0, 0),     // Error
        wxColour(196, 0, 0),     // Unterminated string
        wxColour(178, 140, 0),   // System command
        wxColour(0, 65, 165),    // CSV column 1
        wxColour(20, 105, 40),   // CSV column 2
        wxColour(140, 40, 140),  // CSV column 3
        wxColour(140, 75, 0),    // CSV column 4
        wxColour(0, 105, 110),   // CSV column 5
        wxColour(151, 38, 49),   // CSV column 6
    };
}

Palette DarkPalette()
{
    return {wxColour(223, 226, 230), wxColour(34, 37, 42), wxColour(140, 183, 115),
        wxColour(145, 177, 255), wxColour(235, 179, 233), wxColour(230, 190, 128),
        wxColour(213, 218, 234), wxColour(119, 205, 211), wxColour(241, 180, 109),
        wxColour(255, 136, 137), wxColour(255, 149, 159), wxColour(237, 195, 115),
        wxColour(143, 188, 255), wxColour(118, 213, 187), wxColour(243, 137, 152),
        wxColour(242, 194, 118), wxColour(115, 203, 228), wxColour(212, 173, 240)};
}

wxString ColorRoleLabel(ColorRole role)
{
    static constexpr const char* labels[] = {
        "Text", "Background", "Comments", "Keywords", "Strings", "Numbers",
        "Operators", "Types and names", "Preprocessor directives", "Syntax errors",
        "Unterminated strings", "System commands",
        "CSV column 1", "CSV column 2", "CSV column 3", "CSV column 4",
        "CSV column 5", "CSV column 6",
    };
    static_assert(sizeof(labels) / sizeof(labels[0]) ==
                  static_cast<std::size_t>(Role::Count));
    return wxString::FromAscii(labels[static_cast<std::size_t>(role)]);
}

void ConfigureHighlighting(wxStyledTextCtrl& editor, Language language,
                           const wxFont& font, const Palette& palette, bool folding)
{
    const auto& definition = Definition(language);
    editor.SetLexer(definition.lexer);
    editor.SetProperty("fold", folding ? "1" : "0");
    editor.SetIdleStyling(language == Language::Csv ? wxSTC_IDLESTYLING_AFTERVISIBLE : wxSTC_IDLESTYLING_NONE);
    editor.StyleSetFont(wxSTC_STYLE_DEFAULT, font);
    editor.StyleSetSizeFractional(wxSTC_STYLE_DEFAULT,
                                 static_cast<int>(std::lround(font.GetFractionalPointSize() * 100)));
    editor.StyleSetForeground(wxSTC_STYLE_DEFAULT, Color(palette, Role::Text));
    editor.StyleSetBackground(wxSTC_STYLE_DEFAULT, Color(palette, Role::Background));
    editor.StyleClearAll();
    editor.SetCaretForeground(Color(palette, Role::Text));
    editor.StyleSetForeground(wxSTC_STYLE_BRACELIGHT, wxColour(12, 43, 23));
    editor.StyleSetBackground(wxSTC_STYLE_BRACELIGHT, wxColour(143, 218, 158));
    editor.StyleSetForeground(wxSTC_STYLE_BRACEBAD, wxColour(73, 15, 19));
    editor.StyleSetBackground(wxSTC_STYLE_BRACEBAD, wxColour(253, 153, 158));

    for (const auto& group : definition.colors) {
        for (const int style : group.styles) {
            editor.StyleSetForeground(style, Color(palette, group.role));
            if (group.role == Role::Comment &&
                !(language == Language::Diff && style == wxSTC_DIFF_ADDED))
                editor.StyleSetItalic(style, true);
        }
    }
    for (int list = 0; list < 8; ++list) {
        // Different languages can share a lexer. Clear any old keyword lists.
        const char* words = list < static_cast<int>(definition.keywords.size())
            ? definition.keywords.begin()[list] : "";
        editor.SetKeyWords(list, wxString::FromAscii(words));
    }

    editor.SetProperty("lexer.cpp.backquoted.strings",
                       language == Language::Go || language == Language::JavaScript ? "1" : "0");
    editor.SetProperty("lexer.cpp.allow.dollars", language == Language::JavaScript ? "1" : "0");
    editor.SetProperty("lexer.cpp.triplequoted.strings",
                       language == Language::Java || language == Language::Kotlin ||
                       language == Language::Swift || language == Language::Dart ? "1" : "0");
    editor.SetProperty("lexer.json.allow.comments", "1");

    if (language == Language::Csv) {
        for (int column = 0; column < csvColorCount; ++column) {
            const auto role = static_cast<Role>(static_cast<int>(Role::Csv1) + column);
            editor.StyleSetForeground(csvFirstStyle + column, Color(palette, role));
        }
    }

    // Clearing styles fills the document with style 0 and can leave Scintilla's
    // styling cursor at the end. Rewind it before asking the lexer (or the CSV
    // style-needed event handler) to style the first page. Scrolling styles the
    // rest on demand so opening large files does not require a full lexer pass.
    editor.ClearDocumentStyle();
    editor.StartStyling(0);
    if (definition.lexer != wxSTC_LEX_NULL && editor.GetLength() > 0) {
        constexpr int initialLines = 256;
        constexpr int initialBytes = 64 * 1024;
        int end = editor.PositionFromLine(initialLines);
        if (end < 0)
            end = editor.GetLength();
        if (end > initialBytes)
            end = editor.PositionFromLine(editor.LineFromPosition(initialBytes));
        // A long first line is handled by paint rather than by a second
        // potentially expensive lexer pass while the tab is being created.
        if (end > 0)
            editor.Colourise(0, end);
    }
    editor.Refresh();
}

void StyleCsv(wxStyledTextCtrl& editor, int endPosition)
{
    const int documentEnd = editor.GetLength();
    if (endPosition > documentEnd)
        endPosition = documentEnd;
    const int endStyled = editor.GetEndStyled();
    if (endPosition <= endStyled)
        return;

    // Recompute complete physical lines. When an edit changes a multiline
    // field, continue into cached lines while the outgoing state differs.
    const int first = editor.LineFromPosition(endStyled);
    const int requiredLast = editor.LineFromPosition(endPosition - 1);
    const int lineCount = editor.GetLineCount();
    int state = first == 0 ? 0 : editor.GetLineState(first - 1) & (csvCachedState - 1);
    int start = editor.PositionFromLine(first);
    int extraStart = start;
    bool stateChanged = true;
    std::vector<char> styles;
    editor.StartStyling(start);

    for (int line = first; line < lineCount && start < documentEnd; ++line) {
        const int end = line + 1 < lineCount ? editor.PositionFromLine(line + 1) : documentEnd;
        const int previous = editor.GetLineState(line);
        if (line > requiredLast && (!stateChanged || !(previous & csvCachedState)
                                     || end - extraStart > csvPropagationBytes))
            break;

        const int length = end - start;
        const auto raw = editor.GetTextRangeRaw(start, end);
        const auto* bytes = raw.data();
        if (!bytes)
            return;
        styles.resize(length);
        int column = state % csvColorCount;
        bool quoted = state >= csvQuotedState;
        bool atFieldStart = !quoted;
        for (int index = 0; index < length; ++index) {
            const char byte = bytes[index];
            styles[index] = static_cast<char>(csvFirstStyle + column);
            if (byte == '"') {
                if (quoted && index + 1 < length && bytes[index + 1] == '"')
                    styles[++index] = static_cast<char>(csvFirstStyle + column);
                else if (quoted || atFieldStart)
                    quoted = !quoted;
                atFieldStart = false;
            } else if (byte == ',' && !quoted) {
                styles[index] = 0;
                column = (column + 1) % csvColorCount;
                atFieldStart = true;
            } else if ((byte == '\r' || byte == '\n') && !quoted) {
                styles[index] = 0;
                column = 0;
                atFieldStart = true;
            } else {
                atFieldStart = false;
            }
        }

        state = column + (quoted ? csvQuotedState : 0);
        const int nextState = csvCachedState | state;
        stateChanged = nextState != previous;
        if (stateChanged)
            editor.SetLineState(line, nextState);
        editor.SetStyleBytes(length, styles.data());
        start = end;
        if (line == requiredLast)
            extraStart = end;
    }
}

}  // namespace edlite
