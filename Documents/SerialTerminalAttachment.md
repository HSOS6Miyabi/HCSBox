# Serial terminal attachment and retry

HCSBox opens the serial relay's local data and status pipes as one pair.
An incomplete attempt releases both handles before retrying, so a busy
status pipe does not tie up a spare data slot. The two pipes must report the
same Windows server process ID before the terminal sends or displays data.
If the relay changes in the middle of attachment, open a new terminal from
HCSBox rather than attaching to an unmatched pair.

The terminal waits up to five seconds for a missing or busy relay. Press
Ctrl+] during that wait to cancel. Keystrokes entered before attachment are
not sent. If all relay session slots stay busy, close an unused serial terminal
and reopen. If an established relay disconnects, the terminal does not
automatically reconnect or replay unsent input. Reopen it from HCSBox.

This is separate from an exclusive upstream guest UART being busy. In that
case, the worker's relay stays connected to the terminal and retries the
upstream while its status says that another client holds the port.
