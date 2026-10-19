{ config, lib, ... }:

{
  options.mobile.development.kernelTracing = lib.mkEnableOption "kernel tracing facilities for mobile driver development";

  config = lib.mkIf config.mobile.development.kernelTracing {
    # These facilities must be built into the kernel. Runtime tracing stays
    # opt-in: individual investigations own their events and trace instances.
    mobile.kernel.structuredConfig = [
      (
        helpers: with helpers; {
          FTRACE = yes;
          FUNCTION_TRACER = yes;
          FUNCTION_GRAPH_TRACER = yes;
          DYNAMIC_FTRACE = yes;
          KPROBES = yes;
          KRETPROBES = yes;
          KPROBE_EVENTS = yes;
        }
      )
    ];

    # Resolve newly enabled dependencies, then let the kernel builder validate
    # every structured requirement against the resulting configuration.
    mobile.boot.stage-1.kernel.useStrictKernelConfig = false;
  };
}
