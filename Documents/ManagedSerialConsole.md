# Managed serial console
The background VM worker now starts one local relay for each configured COM
port. Disconnecting the HCSBox console does not stop the relay. Use the
matching serial button in the connected HCSBox console. Authenticated
runtime status also reports the relay paths as `SerialRelay1` and
`SerialRelay2`, so log consumers can connect to a relay instead of taking
exclusive ownership of the VM's UART. A relay address matches the previous
debugger pipe name for the same upstream path; if the upstream path is
changed, rediscover the relay. If the worker itself exits, reconnect clients
to the replacement worker. A supervisor restart that leaves the worker alive
does not close its relay connections.

## Local access for a managed VM
SYSTEM workers default to SYSTEM and elevated administrators; there is no
default grant to the current interactive account. To authorize the medium
integrity desktop token of the **same account** as the registering admin,
stop the managed VM, finish pending actions, and create `serial-grant.json`:

```json
{
  "Action": "SerialDesktopGrant",
  "Root": "C:\\ProgramData\\Example\\Runtime",
  "ServiceName": "ExampleHcsRuntime",
  "Id": "<registered VM GUID>",
  "Allow": true
}
```

Use the ID, service name and root from the same registration. Run from that
account's elevated terminal:

```powershell
& .\NanaBox.exe --runtime-service-action .\serial-grant.json .\serial-result.json
```

Set `Allow` to `false` to revoke your account's grant. No SID is accepted
from request data. The action does not change the VM policy, configuration
or power state. It refuses to replace or revoke another account's grant;
use the existing administrator Register workflow for that deliberate change,
copying the current Policy to avoid resetting it. The result records the
catalog decision, not a relay connection. The next worker reads the grant
when it records that startup is beginning. No GUI is provided to change
this grant. Local administrators retain
elevated access; remote pipe clients are rejected. This grant is separate
from guest filesystem access. Desktop relay clients should request specific
data and attribute read/write rights (not generic write, which also grants
the ability to create server instances).
