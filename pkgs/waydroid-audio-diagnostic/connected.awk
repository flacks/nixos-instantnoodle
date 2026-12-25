# Some builds add ANSI colour even when stdout is a pipe.
{ gsub(/\033\[[0-9;]*m/, "") }
/^Device / { count++ }
END { print count+0 }
