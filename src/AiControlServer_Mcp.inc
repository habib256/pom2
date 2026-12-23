// SPDX-License-Identifier: GPL-3.0-or-later
// Included in AiControlServer.cpp inside pom2, with sockets enabled.
void AiControlServer::handleMcp(socket_t fd, const Request& req)
{
    if (req.method!="POST") return sendJsonError(fd,405,"POST only","POST");
    using mcp::str;
    std::string id="null";
    auto reply = [&](int status, const std::string& field) {
        sendResponse(fd,status,"application/json","{\"jsonrpc\":\"2.0\",\"id\":"+id+","+field+"}");
    };
    auto fail = [&](int status, int code, const std::string& message) {
        reply(status,"\"error\":{\"code\":"+std::to_string(code)+",\"message\":\""+jsonEscape(message)+"\"}");
    };
    mcp::Fields root, params, meta;
    if (!mcp::Reader(req.body).object(root)) return fail(400,-32700,"Invalid JSON object");
    const auto method=str(root["method"]);
    const bool notification = !root.count("id");
    if (!notification) {
        const auto& raw=root["id"];
        if (raw.empty() || (raw[0]!='"' && raw.find_first_not_of("-0123456789")!=raw.npos))
            return fail(400,-32600,"Invalid request ID");
        id=raw;
    }
    if (str(root["jsonrpc"])!="2.0" || method.empty()) return fail(400,-32600,"Invalid request");
    if (root.count("params") && !mcp::Reader(root["params"]).object(params))
        return fail(400,-32602,"Expected params object");
    if (params.count("_meta") && !mcp::Reader(params["_meta"]).object(meta))
        return fail(400,-32602,"Invalid metadata");
    const auto version=str(meta["io.modelcontextprotocol/protocolVersion"]);
    const auto header=req.headerValue("MCP-Protocol-Version");
    const auto name=str(params["name"]);
    const bool modern=!version.empty() || header=="2026-07-28" || method=="server/discover";
    if (modern && (version.empty() || version!=header || req.headerValue("Mcp-Method")!=method ||
                   (method=="tools/call" && req.headerValue("Mcp-Name")!=name)))
        return fail(400,-32020,"HeaderMismatch");
    // [B] MCP 2026-07-28, UnsupportedProtocolVersionError: `data` carries both
    // `supported` and `requested`. The version is the client's text: escaped,
    // and cut at 64 bytes (a real one has 10) with what is not ASCII replaced,
    // so that a cut cannot leave half a UTF-8 character in the JSON.
    if (modern && version!="2026-07-28") {
        std::string asked=version.substr(0,64);
        for (char& c : asked) if (static_cast<unsigned char>(c)>=0x7F) c='?';
        return reply(400,R"("error":{"code":-32022,"message":"Unsupported protocol version","data":{"supported":["2026-07-28","2025-11-25"],"requested":")"+jsonEscape(asked)+"\"}}");
    }
    if (modern) {
        mcp::Fields infoFields, caps;
        if (!mcp::Reader(meta["io.modelcontextprotocol/clientInfo"]).object(infoFields) ||
            str(infoFields["name"]).empty() || str(infoFields["version"]).empty() ||
            !mcp::Reader(meta["io.modelcontextprotocol/clientCapabilities"]).object(caps))
            return fail(400,-32602,"Missing client metadata");
    }
    if (notification) return sendResponse(fd,202,"application/json","");
    auto result = [&](const std::string& fields) {
        reply(200,"\"result\":{" + std::string(modern ? "\"resultType\":\"complete\"," : "") + fields+"}");
    };
    const std::string info=R"({"name":"POM2","version":"1.0"})";
    if (method=="server/discover")
        return result(R"("supportedVersions":["2026-07-28"],"ttlMs":60000,"cacheScope":"private","capabilities":{"tools":{}},"_meta":{"io.modelcontextprotocol/serverInfo":)"+info+"}");
    if (method=="initialize" && !modern) {
        const auto requested=str(params["protocolVersion"]);
        const auto legacy=requested=="2025-06-18" || requested=="2025-03-26" ? requested : "2025-11-25";
        return result("\"protocolVersion\":\""+legacy+"\",\"capabilities\":{\"tools\":{}},\"serverInfo\":"+info);
    }
    if (method=="ping") return reply(200,modern ? R"("result":{"resultType":"complete"})" : R"("result":{})");
    if (method=="tools/list") {
        std::string list;
        for (const auto& t : mcp::tools) {
            if (!list.empty()) list+=',';
            list+="{\"name\":\""+std::string(t.name)+"\",\"description\":\""+jsonEscape(t.description)+
                  "\",\"inputSchema\":"+mcp::schema(t)+"}";
        }
        return result("\"ttlMs\":60000,\"cacheScope\":\"private\",\"tools\":["+list+"]");
    }
    if (method!="tools/call") return fail(404,-32601,"Method not found");
    for (const auto& t : mcp::tools) {
        if (name!=t.name) continue;
        Request call;
        call.method=t.verb;
        call.path=t.path;
        call.body=params.count("arguments") ? params["arguments"] : "{}";
        mcp::Fields args;
        if (!mcp::Reader(call.body).object(args) || mcp::schema(t,&args).empty())
            return fail(400,-32602,"Arguments do not match tool schema");
        if (call.path=="/mem") {
            const auto bank=str(args["bank"]);
            if (!bank.empty() && bank!="main" && bank!="aux" && bank!="cpu")
                return fail(400,-32602,"Invalid memory bank");
            call.query="addr="+args["addr"]+"&len="+args["len"]+"&bank="+bank;
        }
        if (call.method=="GET" && call.path!="/mem") {
            for (const auto& pair : args) {
                if (!call.query.empty()) call.query+='&';
                call.query+=pair.first+"="+pair.second;
            }
        }
        toolBody_.clear();
        toolStatus_=0;
        dispatch(kInvalidSocket,call);
        const auto text=jsonEscape(toolBody_);
        toolBody_.clear();
        return result("\"content\":[{\"type\":\"text\",\"text\":\""+text+"\"}],\"isError\":"+
                      (toolStatus_==200 ? "false" : "true"));
    }
    fail(400,-32602,"Unknown tool");
}

void AiControlServer::handleDebug(socket_t fd, const Request& req)
{
    const auto op=req.path.substr(7);
    if (req.method!=(op=="stack" ? "GET" : "POST")) return sendJsonError(fd,405,"Invalid method",op=="stack" ? "GET" : "POST");
    if (!ctrl_ || ctrl_->machineRebuilding()) return sendJsonError(fd,409,"Machine unavailable");
    if (op=="track_stack") {
        bool enabled=false;
        if (jsonFindValueAt(req.body,"enabled")==std::string::npos ||
            !jsonOptionalBoolOk(req.body,"enabled",enabled))
            return sendJsonError(fd,400,"Expected enabled flag");
        {
            auto st=ctrl_->lockState();
            ctrl_->debugger().trackCalls(enabled);
            ctrl_->syncDebugHook();
        }
        return sendJsonOk(fd,"{}");
    }
    if (op=="stack") {
        std::ostringstream frames;
        {
            auto st=ctrl_->lockState();
            const auto pc=st.cpu().getProgramCounter();
            frames << "{\"frames\":[{\"pc\":" << pc << ",\"pc_bank\":\""
                   << st.memory().debugBank(pc).text() << "\",\"slot\":0}";
            const auto& calls=ctrl_->debugger().callers();
            for (auto it=calls.rbegin();it!=calls.rend();++it)
                frames << ",{\"pc\":" << it->site.addr << ",\"pc_bank\":\""
                       << it->site.bank.text() << "\",\"slot\":" << unsigned(it->slot) << "}";
            frames << "]}";
        }
        return sendJsonOk(fd,frames.str());
    }
    if (op=="symbol") {
        const auto path=fencedPath(jsonGetString(req.body,"path"),true);
        if (!path) return sendJsonError(fd,400,"Invalid symbol file path");
        std::ifstream file(fsPath(*path),std::ios::binary|std::ios::ate);
        auto n=file.tellg();
        if (n<=0 || n>16*1024*1024) return sendJsonError(fd,400,"Expected symbol file up to 16 MiB");
        std::string source(size_t(n),'\0'), why;
        if (!file.seekg(0).read(source.data(),n)) return sendJsonError(fd,400,"Cannot read symbol file");
        DebuggerSymbols symbols;
        cc65dbg::Conversion converted;
        const bool dbg=cc65dbg::isDebugFilePath(*path);
        if ((dbg && !cc65dbg::toSymbols(source,converted,why)) ||
            !symbols.load(dbg ? converted.text : source,why)) return sendJsonError(fd,400,why);
        DebugAddress at;
        if (!symbols.resolveLocation(jsonGetString(req.body,"symbol"),at))
            return sendJsonError(fd,404,"Unknown symbol");
        return sendJsonOk(fd,"{\"addr\":"+std::to_string(at.addr)+",\"bank\":\""+at.bank.text()+"\"}");
    }
    long timeout=2000;
    if (!jsonOptionalIntOk(req.body,"timeout_ms",timeout) || timeout<0 || timeout>30000 ||
        (!timeout && op!="continue" && op!="wait_text")) return sendJsonError(fd,400,"Invalid timeout_ms");
    DebugAddress at;
    if (op=="run_until" || op=="breakpoint" || op=="watch") {
        long addr;
        auto bank=jsonGetString(req.body,"bank");
        if (!jsonGetInt(req.body,"addr",addr) || addr<0 || addr>65535 ||
            (!bank.empty() && !DebugBank::parse(bank,at.bank))) return sendJsonError(fd,400,"Invalid address or bank");
        at.addr=uint16_t(addr);
        if (!namesCell(at)) return sendJsonError(fd,400,"Bank does not map this address");
        if (op=="watch") {
            long last=addr;
            const auto mode=jsonGetString(req.body,"access");
            if (!jsonOptionalIntOk(req.body,"last",last) || last<addr || last>65535 ||
                (mode!="read" && mode!="write" && mode!="both" && mode!="none"))
                return sendJsonError(fd,400,"Invalid access or last address");
            const auto access=mode=="read"?Debugger::Read:mode=="write"?Debugger::Write:
                              mode=="both"?Debugger::ReadWrite:Debugger::None;
            bool valid;
            {
                auto st=ctrl_->lockState();
                valid=ctrl_->debugger().setWatchRange(at.addr,uint16_t(last),access,at.bank);
                if (valid) ctrl_->syncDebugHook();
            }
            if (!valid) return sendJsonError(fd,400,"Invalid bank for range");
            return sendJsonOk(fd,"{}");
        }
        if (op=="breakpoint") {
            bool remove=false, exclusive=false;
            std::string why;
            Debugger::Condition predicate;
            const auto expression=jsonGetString(req.body,"condition");
            if (!expression.empty() && !predicate.compile(expression,why))
                return sendJsonError(fd,400,why);
            if (!jsonOptionalBoolOk(req.body,"exclusive",exclusive))
                return sendJsonError(fd,400,"Invalid exclusive flag");
            bool conflict=false;
            if (!jsonOptionalBoolOk(req.body,"remove",remove)) return sendJsonError(fd,400,"Invalid remove flag");
            {
                auto st=ctrl_->lockState();
                auto& d=ctrl_->debugger();
                if (exclusive) {
                    const auto existing=d.bankBreakpoints();
                    conflict=std::find(existing.begin(),existing.end(),physicalCell(at))!=existing.end();
                }
                if (conflict) { /* report after releasing the state lock */ }
                else if (remove) d.removeBreakpoint(at.addr,at.bank);
                else {
                    if (at.bank.kind==DebugBank::Any) {
                        if (!d.hasBreakpoint(at.addr)) d.addBreakpoint(at.addr);
                    } else {
                        const auto banked=d.bankBreakpoints();
                        if (std::find(banked.begin(),banked.end(),physicalCell(at))==banked.end())
                            d.addBreakpoint(at.addr,at.bank);
                    }
                    if (jsonFindValueAt(req.body,"condition")!=std::string::npos)
                        d.setCondition(at,!expression.empty(),predicate,st.cpu());
                    d.enable(at,false);
                }
                ctrl_->syncDebugHook();
            }
            if (conflict) return sendJsonError(fd,409,"Breakpoint already exists in POM2");
            return sendJsonOk(fd,"{\"addr\":"+std::to_string(addr)+",\"bank\":\""+at.bank.text()+"\"}");
        }
    }
    using Clock=std::chrono::steady_clock;
    const auto deadline=Clock::now()+std::chrono::milliseconds(timeout);
    if (op=="wait_text") {
        const auto text=jsonGetString(req.body,"text");
        if (text.empty()) return sendJsonError(fd,400,"Missing text");
        for (;;) {
            CapturedScreenText screen;
            {
                auto st=ctrl_->lockState();
                screen=captureTextScreen(st.memory());
            }
            if (screen.text.find(text)!=std::string::npos)
                return sendJsonOk(fd,"{\"text\":\""+jsonEscape(screen.text)+"\"}");
            if (stopRequested_ || Clock::now()>=deadline) return sendJsonError(fd,409,"Screen wait timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    if (op=="pause") ctrl_->stop();
    else if (op=="continue") {
        { auto st=ctrl_->lockState(); ctrl_->debugResume(); }
        if (!ctrl_->trySetRunning()) return sendJsonError(fd,409,"Cannot resume");
        if (!timeout) return sendJsonOk(fd,"{\"resumed\":true}");
    } else if (op=="step_back" || op=="run_back") {
        ctrl_->stop();
        if (!(op=="step_back" ? ctrl_->debugStepBack() : ctrl_->debugRunBack()))
            return sendJsonError(fd,409,"Rewind history unavailable");
    } else if (op=="step" || op=="step_over" || op=="step_out" || op=="run_until") {
        ctrl_->stop();
        if (op=="step") ctrl_->debugStepInstruction();
        if (op=="step_over") ctrl_->debugStepOver();
        if (op=="step_out") ctrl_->debugStepOut();
        if (op=="run_until") ctrl_->debugRunToCursor(at.addr,at.bank);
    } else return sendJsonError(fd,404,"Unknown debugger operation");
    while (ctrl_->getMode()!=EmulationController::Mode::Stopped) {
        if (stopRequested_ || Clock::now()>=deadline) {
            ctrl_->stop();
            if (op=="step_over" || op=="step_out" || op=="run_until") {
                auto st=ctrl_->lockState();
                ctrl_->debugger().clearTransient();
                ctrl_->syncDebugHook();
            }
            return sendJsonError(fd,409,"Execution timed out and was paused");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    handleCpuGet(fd,req);
}
