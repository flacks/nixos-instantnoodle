This optional test module submits one request to the existing operational MHI
recovery owner. It contains no reset implementation and is not installed or
autoloaded by phone configurations. Loading without `armed` does nothing.

An armed test requires a positive `expected_generation` and the exact original
MHI `controller` name. It pins the original Qualcomm17cb:0306 PCI device at
domain2/bus1/device0, refuses a busy device lock, holds that lock against driver removal, finds the
unique MHI controller child, takes the existing short recovery lifetime lease,
and validates the unblocked current context before one generation-bound
request. Every reference and lease is released before returning. The exit
function performs no hardware action and owns no asynchronous callbacks.

Build only against the exact booted kernel's derivation, configuration and
full-build Module.symvers, using its persistent ccache toolchain. The package
executes actual-source behavioral tests and full native Kbuild/modpost, then
checks ARM64, matching vermagic, restricted MHI imports and no autoload alias.
The host compatibility fixture proves caller behavior; it is not a kernel ABI
or hardware model. The native build supplies the real headers and symbols.

Live loading requires a separate reviewed, approved and journalled test packet
with fresh boot/kernel/controller/generation checks and a recovery transport.
Do not load this module to bypass an unresolved modem ownership state. A lost
load reply is unknown: reconcile the real kernel generation and coordinator
journal instead of retrying. Keep the successful armed module loaded until the
packet's cleanup step, so a second load cannot repeat the request. An injected
request does not by itself qualify a spontaneous firmware fault, repeated
recovery, voice/SMS delivery or the complete recovery goal.
