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
stop the managed VM and run the following service action from that account's
elevated terminal (using an administrator account distinct from the desktop
account would authorize the administrator, not that desktop account):

```powershell
& .\NanaBox.exe --runtime-service-action .\register-serial.json .\serial-result.json
```

Example `register-serial.json`; replace the paths and service name with the
existing registration's values. When setting this on an existing registration,
copy its current Policy into this request: Register also updates that policy,
and omitting it resets the policy to defaults.

```json
{
  "Action": "Register",
  "Root": "C:\\ProgramData\\Example\\Runtime",
  "ServiceName": "ExampleHcsRuntime",
  "ConfigurationPath": "C:\\VMs\\example\\Example.7b",
  "Policy": {},
  "AuthorizeRegistrarSerialConsole": true
}
```

No SID is accepted from request data. The grant only applies after the next
worker starts; set the field to `false` in an otherwise equivalent stopped
registration request to revoke. Omitting the field preserves an existing
grant. No UI is provided to change this grant. Local administrators retain
elevated access; remote pipe clients are rejected. This grant is separate
from guest filesystem access. Desktop relay clients should request specific
data and attribute read/write rights (not generic write, which also grants
the ability to create server instances).
