# Accept the SM8250 TLMM pinmux, GPIO, then pinmux files in that order.
# Print nothing unless all four readings have two unclaimed snapshots.
BEGIN {
    n = split("7 83 110 111", pin)
    for (i = 1; i <= n; i++)
        want[pin[i]] = 1
}
ARGIND == 1 || ARGIND == 3 {
    if ($1 == "pin" && $2 in want) {
        if ($3 != "(GPIO_" $2 "):" || $4 != "UNCLAIMED" || NF != 4)
            bad = 1
        owners[ARGIND, $2]++
    }
    next
}
ARGIND != 2 { bad = 1; next }
/^gpiochip/ {
    tlmm = /^gpiochip[0-9]+: 181 GPIOs, parent: platform\/f100000\.pinctrl, f100000\.pinctrl:$/
    if (tlmm)
        chips++
    next
}
tlmm && /^ *gpio(7|83|110|111)[ :]/ {
    if ($2 != ":" || $3 !~ /^(in|out)$/ || $4 !~ /^(high|low)$/ ||
        $5 !~ /^func[0-7]$/ || $6 !~ /^([2468]|1[0246])mA$/ ||
        !((NF == 7 && $7 == "keeper") ||
          (NF == 8 && ($7 " " $8) ~ /^(pull up|pull down|no pull)$/)))
        bad = 1
    p = substr($1, 5)
    if (p in lines)
        bad = 1
    $1 = $1
    lines[p] = $0
}
END {
    if (ARGC != 4 || chips != 1 || bad)
        exit 1
    for (i = 1; i <= n; i++)
        if (owners[1, pin[i]] != 1 || owners[3, pin[i]] != 1 || !(pin[i] in lines))
            exit 1
    for (i = 1; i <= n; i++)
        print lines[pin[i]]
}
