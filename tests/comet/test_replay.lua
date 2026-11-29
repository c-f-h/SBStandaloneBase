local root = arg[1]
local count = 1500
local uri = "http://127.0.0.1:9000/cometd"

local function request(sink, endpoint, events)
    return {
        events = events,
        endpoint = endpoint,
        t_body = function(self) return self.events end,
        t_getResponseSink = function() return sink end,
    }
end

package.loaded["jive.net.CometRequest"] = request
package.loaded.json = { decode = function(body) return body end }
local replay = dofile(root .. "/applet/CometReplay.lua")

local function newSocket()
    local socket = { t_httpSendRequests = {}, t_httpRecvRequests = {}, sent = {} }
    function socket:fetch(req)
        table.insert(self.t_httpSendRequests, req)
        self:t_sendDequeueIfIdle()
    end
    function socket:t_sendDequeueIfIdle() self:t_sendDequeue() end
    function socket:t_sendDequeue()
        local nextRequest = table.remove(self.t_httpSendRequests, 1)
        if not nextRequest then return end
        assert(not self.t_httpRecvRequest, "request was pipelined")
        self.t_httpRecvRequest = nextRequest
        self.sent[#self.sent + 1] = nextRequest
    end
    function socket:t_recvComplete() self.t_httpRecvRequest = nil end
    function socket:close()
        self.t_httpRecvRequest = nil
        self:t_sendDequeue()
    end
    return socket
end

local events = {}
for id = 1, count do
    events[id] = { id = id, channel = "/slim/request" }
end
local acknowledged = 0
local function sink(id)
    acknowledged = acknowledged + 1
    assert(id == acknowledged)
end

local comet = { uri = uri, rhttp = newSocket() }
function comet:setEndpoint() self.rhttp = newSocket() end
replay.bind(comet)
replay.bind(comet)
local socket = comet.rhttp
socket:fetch(request(sink, uri, events))
assert(#socket.sent == 1 and #socket.t_httpSendRequests == count - 1)

local later = request(sink, uri, {{ id = count + 1 }})
for id = 1, count + 1 do
    local sent = assert(socket.t_httpRecvRequest)
    assert(#sent.events == 1 and sent.events[1].id == id and sent.endpoint == uri)
    sent:t_getResponseSink()(id)
    if id == 1 then socket:fetch(later) end -- a callback queued another request
    assert(#socket.sent == id)
    socket:t_recvComplete()
end
assert(acknowledged == count + 1 and socket.sent[count + 1] == later)

socket:fetch(request(sink, uri, events))
socket:close("connection lost")
assert(not socket.t_httpRecvRequest and #socket.t_httpSendRequests == 0)
comet:setEndpoint()
assert(comet.rhttp ~= socket)
comet.rhttp:fetch(request(sink, uri, events))
assert(#comet.rhttp.sent == 1 and #comet.rhttp.sent[1].events == 1)
