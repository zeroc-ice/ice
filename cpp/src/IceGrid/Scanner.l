%top{
// Copyright (c) ZeroC, Inc.

#include "../Ice/ScannerConfig.h"
#include <cstdint>

// NOLINTBEGIN

}

%{

#include "Ice/Ice.h"
#include "Parser.h"
#include "Grammar.h"

#include <iostream>

using namespace std;
using namespace Ice;
using namespace IceGrid;

namespace
{
    const map<string_view, int> keywordMap = {
        {"help", ICEGRID_HELP},
        {"quit", ICEGRID_EXIT},
        {"exit", ICEGRID_EXIT},
        {"application", ICEGRID_APPLICATION},
        {"server", ICEGRID_SERVER},
        {"adapter", ICEGRID_ADAPTER},
        {"add", ICEGRID_ADD},
        {"remove", ICEGRID_REMOVE},
        {"list", ICEGRID_LIST},
        {"shutdown", ICEGRID_SHUTDOWN},
        {"describe", ICEGRID_DESCRIBE},
        {"properties", ICEGRID_PROPERTIES},
        {"property", ICEGRID_PROPERTY},
        {"status", ICEGRID_STATUS},
        {"pid", ICEGRID_PID},
        {"endpoints", ICEGRID_ENDPOINTS},
        {"start", ICEGRID_START},
        {"stop", ICEGRID_STOP},
        {"signal", ICEGRID_SIGNAL},
        {"stdout", ICEGRID_STDOUT},
        {"stderr", ICEGRID_STDERR},
        {"node", ICEGRID_NODE},
        {"registry", ICEGRID_REGISTRY},
        {"ping", ICEGRID_PING},
        {"load", ICEGRID_LOAD},
        {"processors", ICEGRID_SOCKETS},
        {"sockets", ICEGRID_SOCKETS},
        {"activation", ICEGRID_ACTIVATION},
        {"object", ICEGRID_OBJECT},
        {"find", ICEGRID_FIND},
        {"show", ICEGRID_SHOW},
        {"copying", ICEGRID_COPYING},
        {"warranty", ICEGRID_WARRANTY},
        {"diff", ICEGRID_DIFF},
        {"update", ICEGRID_UPDATE},
        {"instantiate", ICEGRID_INSTANTIATE},
        {"template", ICEGRID_TEMPLATE},
        {"service", ICEGRID_SERVICE},
        {"enable", ICEGRID_ENABLE},
        {"disable", ICEGRID_DISABLE},
    };

    void yynoreturn fatalError(const char* msg);
    string parseDoubleQuotedString();
    string parseSingleQuotedString();
}

// Override some of the functions flex auto-generates with our own implementations.
#define YY_INPUT(buf, result, maxSize) parser->getInput(buf, result, maxSize)
#define YY_FATAL_ERROR(msg) fatalError(msg);

%}

  /* Instructs flex to not suppress any warnings when generating the scanner. */
%option warn
  /* By default flex will 'default match' any text it encounters that doesn't match any specified rules. This
   * option disables default-matching (it throws 'scanner jammed' instead) to make grammar holes more obvious. */
%option nodefault
  /* Directs flex to generate a scanner tailored for use by bison.
   * These options change the signature of the main lexing function, which must match the one declared in Grammar.y */
%option bison-bridge

  /* Ensures flex generates a scanner that supports reading 8-bit characters. */
%option 8bit
  /* Directs flex to generate lookup tables that are better aligned in memory to
   * improve access speeds, even if this means allocating larger tables. */
%option align
  /* Directs flex to store matched text as 'char *' instead of char arrays, for improved performance. */
%option pointer
  /* We always want the scanner to run in interactive mode. */
%option always-interactive

  /* Disables the generation of functions we don't use to reduce clutter, and possibly improve performance. */
%option noyywrap
%option noyy_scan_buffer noyy_scan_bytes noyy_scan_string
%option noyyget_extra noyyset_extra noyyget_leng noyyget_text
%option noyyget_in noyyset_in noyyget_out noyyset_out
%option noyyget_lineno noyyset_lineno noyyget_lloc noyyset_lloc
%option noyyget_lval noyyset_lval noyyget_debug noyyset_debug

WS      [ \t\v\f\r]
NL      [\n]
keyword [[:alpha:]]*

%%

"//" {
    // C++-style comment
    int c;
    do
    {
        c = yyinput();
    }
    while (c != '\n' && c != EOF);
}

"/*" {
    // C-style comment
    while (true)
    {
        int c = yyinput();
        if (c == '*')
        {
            int next = yyinput();
            if (next == '/')
            {
                break;
            }
            else
            {
                unput(next);
            }
        }
        else if (c == EOF)
        {
            parser->warning("EOF in comment");
            break;
        }
    }
}

{WS}*(\\{WS}*{NL})? {
    size_t len = strlen(yytext);
    for (size_t i = 0; i < len; ++i)
    {
        if (yytext[i] == '\\')
        {
            parser->continueLine();
        }
    }
}

{NL}|; {
    return ';';
}

\" {
    // "..."-type strings
    string s = parseDoubleQuotedString();
    yylval->clear();
    yylval->push_back(s);
    return ICEGRID_STRING;
}

\' {
    // '...'-type strings
    string s;
    while (true)
    {
        int c = yyinput();
        if (c == '\'')
        {
            break;
        }
        else if (c == EOF)
        {
            parser->warning("EOF in string");
            break;
        }
        else
        {
            s += static_cast<char>(c);
        }
    }
    yylval->clear();
    yylval->push_back(s);
    return ICEGRID_STRING;
}

. {
    // Simple strings
    string s;
    s += yytext[0];
    while (true)
    {
        int c = yyinput();
        if (c == EOF)
        {
            break;
        }
        else if (c == '"')
        {
            s += parseDoubleQuotedString();
            continue;
        }
        else if (c == '\'')
        {
            s += parseSingleQuotedString();
            continue;
        }
        else if (isspace(c) || c == ';')
        {
            unput(c);
            break;
        }
        s += static_cast<char>(c);
    }

    yylval->clear();
    yylval->push_back(s);

    const auto pos = keywordMap.find(s);
    return pos != keywordMap.end() ? pos->second : ICEGRID_STRING;
}

%%

// NOLINTEND

namespace
{
    // This function is called whenever the scanner encounters an unrecoverable error.
    void yynoreturn fatalError(const char* msg)
    {
        cerr << "fatal error: " << msg << endl
             << "\tlast matched text: '" << yytext << "'" << endl
             << "\tlast scanner state: '" << YY_START << "'" << endl;
        exit(YY_EXIT_FAILURE);
    }

    string
    parseDoubleQuotedString()
    {
        string s;
        while (true)
        {
            int c = yyinput();
            if (c == '"')
            {
                break;
            }
            else if (c == EOF)
            {
                parser->warning("EOF in string");
                break;
            }
            else if (c == '\\')
            {
                int next = yyinput();
                switch (next)
                {
                    case '\\':
                    case '"':
                    {
                        s += static_cast<char>(next);
                        break;
                    }

                    default:
                    {
                        s += static_cast<char>(c);
                        unput(next);
                    }
                }
            }
            else
            {
                s += static_cast<char>(c);
            }
        }
        return s;
    }

    string
    parseSingleQuotedString()
    {
        string s;
        while (true)
        {
            int c = yyinput();
            if (c == '\'')
            {
                break;
            }
            else if (c == EOF)
            {
                parser->warning("EOF in string");
                break;
            }
            else
            {
                s += static_cast<char>(c);
            }
        }
        return s;
    }
}
