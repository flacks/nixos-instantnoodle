# Minimal task environment for loading the exact pinned SwitchRoot source in
# an isolated subprocess. No task graph or real root is modified here.
# JSON is built into the stage-1 loader; the host runner uses ruby -rjson.
module Tasks; end
class SingletonTask; end
STAGE = 1
