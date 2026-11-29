local CometRequest = require("jive.net.CometRequest")
local json = require("json")

local M = {}

local function bindRequestSocket(comet)
    local socket = comet.rhttp
    if not socket or socket._standaloneReplayBound then return end
    socket._standaloneReplayBound = true

    local fetch, dequeue = socket.fetch, socket.t_sendDequeue
    local receiveComplete, close = socket.t_recvComplete, socket.close

    -- sbbase expects requests in sequence. In stock SocketHttp, sendComplete
    -- can otherwise send the next request before the previous reply arrives.
    function socket:t_sendDequeue()
        if self.t_httpRecvRequest or #self.t_httpRecvRequests > 0 then return end
        return dequeue(self)
    end

    function socket:t_recvComplete()
        receiveComplete(self)
        self:t_sendDequeueIfIdle()
    end

    function socket:close(err)
        -- Comet resends outstanding request IDs and subscriptions with the
        -- current client ID. Do not also send slices queued on the old socket.
        self.t_httpSendRequests = {}
        return close(self, err)
    end

    function socket:fetch(request)
        local events = json.decode(request:t_body())
        if #events <= 1 then return fetch(self, request) end

        -- After a disconnect, stock Comet puts every outstanding event in
        -- one POST and retries the same body if it is rejected. Send one event
        -- per POST so both the request and the corresponding reply fit sbbase's
        -- limits, including commands that can each return a large catalog.
        local sink = request:t_getResponseSink()
        for _, event in ipairs(events) do
            fetch(self, CometRequest(sink, comet.uri, { event }))
        end
    end
end

function M.bind(comet)
    if not comet or comet._standaloneReplayBound then return end
    comet._standaloneReplayBound = true
    local setEndpoint = comet.setEndpoint
    function comet:setEndpoint(ip, port, path)
        setEndpoint(self, ip, port, path)
        bindRequestSocket(self)
    end
    bindRequestSocket(comet)
end

return M
