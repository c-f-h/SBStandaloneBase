-- Standalone Radio adapter under the stock ARM integer-optimized Lua runtime.
local root=assert(arg[1],"Radio repository path required")
package.preload["applets.StandaloneRadio.LocalFilePlayback"]=function()
    return dofile(root.."/applet/StandaloneRadio/LocalFilePlayback.lua")
end
dofile(root.."/test/local-file-adapter-test.lua")
