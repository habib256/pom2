// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "DebuggerSymbols.h"
#include <array>
#include <charconv>
#include <memory>
#include <vector>

namespace pom2 {
class DebugExpression {
    enum Op { Literal, A, X, Y, P, SP, PC, Peek, Neg, Not, Invert,
              Or, And, BitsOr, Xor, BitsAnd, Eq, Ne, Le, Ge, Lt, Gt, Plus, Minus };
    struct Token { Op op; uint16_t value = 0; };
    std::vector<Token> program_;
    std::string source_, resolved_;
    struct Parser {
        DebugExpression& out;
        const DebuggerSymbols* symbols;
        std::string_view input;

        void skip() {
            while (!input.empty() && (input.front()==' ' || input.front()=='\t')) input.remove_prefix(1);
        }
        bool take(std::string_view word) {
            skip();
            if (input.substr(0,word.size()) != word) return false;
            out.resolved_ += word;
            input.remove_prefix(word.size());
            return true;
        }
        bool atom(int depth) {
            if (take("(")) return parse(1,depth+1) && take(")");
            if (take("[")) {
                if (!parse(1,depth+1) || !take("]")) return false;
                out.program_.push_back({Peek});
                return true;
            }
            for (auto op : {Neg,Not,Invert}) {
                if (!take(op==Neg ? "-" : op==Not ? "!" : "~")) continue;
                if (!parse(9,depth+1)) return false;
                out.program_.push_back({op});
                return true;
            }
            const auto n = input.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789.$@:");
            auto word=input.substr(0,n);
            if (word.empty()) return false;
            input.remove_prefix(word.size());
            constexpr std::string_view names[]={"A","X","Y","P","SP","PC"};
            std::string upper(word);
            for (char& c:upper) if (c>='a' && c<='z') c-=32;
            for (int i=0;i<6;++i) if (upper==names[i]) {
                out.program_.push_back({Op(A+i)});
                out.resolved_+=word;
                return true;
            }
            uint16_t value=0;
            const auto original = word;
            if (word.front()=='$' || (word.front()>='0' && word.front()<='9')) {
                int base=10;
                if (word.front()=='$') { word.remove_prefix(1); base=16; }
                else if (upper.substr(0,2)=="0X") { word.remove_prefix(2); base=16; }
                const auto digits = base == 16 ? "0123456789abcdefABCDEF" : "0123456789";
                auto r=std::from_chars(word.data(),word.data()+word.size(),value,base);
                if (r.ec!=std::errc{} || r.ptr!=word.data()+word.size()) {
                    // A mixed name such as 2nd can be an imported label. Keep
                    // numeric literals unambiguous when reloading resolved code.
                    if (word.find_first_not_of(digits) == std::string_view::npos ||
                        !symbols || !symbols->resolveName(original, value)) return false;
                }
            } else if (!symbols || !symbols->resolveName(word,value)) return false;
            out.resolved_+=std::to_string(value);
            out.program_.push_back({Literal,value});
            return true;
        }
        bool parse(int minimum,int depth) {
            if (depth>32 || !atom(depth)) return false;
            struct Binary { const char* text; int priority; Op op; };
            static constexpr Binary ops[]={{"||",1,Or},{"&&",2,And},{"|",3,BitsOr},{"^",4,Xor},
                {"&",5,BitsAnd},{"==",6,Eq},{"!=",6,Ne},{"<=",7,Le},{">=",7,Ge},
                {"<",7,Lt},{">",7,Gt},{"+",8,Plus},{"-",8,Minus}};
            for (;;) {
                skip();
                bool found=false;
                for (auto op:ops) {
                    if (input.find(op.text)!=0) continue;
                    if (op.priority<minimum) return true;
                    take(op.text);
                    if (!parse(op.priority+1,depth+1)) return false;
                    out.program_.push_back({op.op});
                    found=true;
                    break;
                }
                if (!found) return true;
            }
        }
    };
public:
    const std::string& source() const { return source_; }
    const std::string& resolved() const { return resolved_; }
    static std::shared_ptr<const DebugExpression> compile(const std::string& text,std::string& error,
                                                          const DebuggerSymbols* symbols) {
        auto expr=std::make_shared<DebugExpression>();
        Parser p{*expr,symbols,text};
        if (text.size()>512 || !p.parse(1,0) || !p.input.empty() || expr->program_.size()>128 ||
            expr->resolved_.size()>512) {
            error="Invalid condition or unknown symbol near: "+std::string(p.input.substr(0,24));
            return {};
        }
        expr->source_=text;
        error.clear();
        return expr;
    }
    template<class Cpu,class Mem>
    bool evaluate(const Cpu& cpu,const Mem* mem) const {
        uint16_t stack[128];
        unsigned n=0;
        for (auto t:program_) {
            if (t.op<=PC) {
                switch (t.op) {
                case Literal: stack[n++]=t.value; break;
                case A: stack[n++]=cpu.getAccumulator(); break;
                case X: stack[n++]=cpu.getXRegister(); break;
                case Y: stack[n++]=cpu.getYRegister(); break;
                case P: stack[n++]=cpu.getStatusRegister(); break;
                case SP: stack[n++]=cpu.getStackPointer(); break;
                default: stack[n++]=cpu.getProgramCounter(); break;
                }
                continue;
            }
            const uint16_t b=stack[--n];
            if (t.op<=Invert) {
                if (t.op==Peek && !mem) return false;
                stack[n++]=uint16_t(t.op==Peek ? mem->peekCpuView(b) :
                                    t.op==Neg ? -b : t.op==Not ? !b : ~b);
                continue;
            }
            auto& a=stack[n-1];
            switch (t.op) {
            case Or:a=a||b;break; case And:a=a&&b;break;
            case BitsOr:a|=b;break; case Xor:a^=b;break; case BitsAnd:a&=b;break;
            case Eq:a=a==b;break; case Ne:a=a!=b;break;
            case Le:a=a<=b;break; case Ge:a=a>=b;break;
            case Lt:a=a<b;break; case Gt:a=a>b;break;
            case Plus:a+=b;break; case Minus:a-=b;break;
            default:return false;
            }
        }
        return stack[0]!=0;
    }
};
}
