{ lib }:
# Keep the stock sound and silent profiles and the phone's existing rhythms.
# Each nonzero step is capped live by Mobile Settings → Haptic strength.
let
  base = builtins.fromJSON (builtins.readFile ./feedback.json);
  quiet = builtins.head base.profiles;
  pulse = event: durations: {
    event-name = event;
    type = "VibraPattern";
    inherit durations;
    magnitudes = builtins.genList (i: if lib.mod i 2 == 0 then 1.0 else 0.0) (
      builtins.length durations
    );
  };
  alarm = [
    250
    250
    250
    250
  ];
in
base
// {
  profiles = [
    (
      quiet
      // {
        feedbacks = map (f: pulse f.event-name f.durations) quiet.feedbacks ++ [
          (pulse "button-pressed" [ 35 ])
          (pulse "button-released" [ 12 ])
          (pulse "key-released" [ 12 ])
          (pulse "window-close" [ 25 ])
          (pulse "bell-terminal" [ 100 ])
          (pulse "message-sent-instant" [ 150 ])
          (pulse "timeout-completed" [ 100 ])
          (pulse "alarm-clock-elapsed" alarm)
          (pulse "theme-demo" alarm)
        ];
      }
    )
  ];
}
