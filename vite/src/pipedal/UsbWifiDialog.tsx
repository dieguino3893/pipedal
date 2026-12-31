import { useEffect, useState } from "react";
import AppBar from "@mui/material/AppBar";
import Button from "@mui/material/Button";
import Checkbox from "@mui/material/Checkbox";
import Divider from "@mui/material/Divider";
import FormControlLabel from "@mui/material/FormControlLabel";
import TextField from "@mui/material/TextField";
import Toolbar from "@mui/material/Toolbar";
import Typography from "@mui/material/Typography";
import ArrowBackIcon from "@mui/icons-material/ArrowBack";
import DialogEx from "./DialogEx";
import IconButtonEx from "./IconButtonEx";
import { extraFetch } from "./ExtraFeaturesApi";

interface UsbWifiDialogProps {
    open: boolean;
    onClose: () => void;
}

interface WifiNetwork {
    ssid: string;
    signal: number;
    security: string;
    saved: boolean;
}

interface WifiState {
    device?: string;
    present?: boolean;
    connected?: string;
    saved?: string[];
    networks?: WifiNetwork[];
    error?: string;
}

interface ActionResult {
    ok?: boolean;
    connected?: boolean;
    error?: string;
}

export default function UsbWifiDialog(props: UsbWifiDialogProps) {
    const { open, onClose } = props;
    const [state, setState] = useState<WifiState>({});
    const [ssid, setSsid] = useState("");
    const [password, setPassword] = useState("");
    const [hidden, setHidden] = useState(false);
    const [message, setMessage] = useState("");
    const [error, setError] = useState("");
    const [busy, setBusy] = useState(false);

    async function load() {
        setBusy(true);
        setError("");
        try {
            const response = await extraFetch<WifiState>("/api/extra/usb-wifi/networks");
            if (response.error) throw new Error(response.error);
            setState(response);
        } catch (err) {
            setError(`Error: ${String(err)}`);
        } finally {
            setBusy(false);
        }
    }

    useEffect(() => {
        if (open) void load();
    }, [open]);

    async function addNetwork(targetSsid: string, targetPassword: string, targetHidden: boolean): Promise<boolean> {
        setBusy(true);
        setError("");
        setMessage(`Guardando ${targetSsid}…`);
        try {
            const response = await extraFetch<ActionResult>("/api/extra/usb-wifi/add", {
                ssid: targetSsid,
                password: targetPassword,
                hidden: targetHidden,
            });
            if (!response.ok) throw new Error(response.error || "No se pudo guardar la red");
            if (response.connected) {
                setMessage(`Conectado a ${targetSsid}`);
            } else {
                setMessage(response.error
                    ? `Guardada, pero no conectó: ${response.error}`
                    : `Guardada. Se conectará cuando la red esté disponible.`);
            }
            await load();
            return true;
        } catch (err) {
            setError(`Error: ${String(err)}`);
            return false;
        } finally {
            setBusy(false);
        }
    }

    async function removeNetwork(targetSsid: string) {
        setBusy(true);
        setError("");
        setMessage(`Quitando ${targetSsid}…`);
        try {
            const response = await extraFetch<ActionResult>("/api/extra/usb-wifi/remove", { ssid: targetSsid });
            if (!response.ok) throw new Error(response.error || "No se pudo quitar la red");
            setMessage(`Red quitada: ${targetSsid}`);
            await load();
        } catch (err) {
            setError(`Error: ${String(err)}`);
        } finally {
            setBusy(false);
        }
    }

    function register(network: WifiNetwork) {
        let networkPassword = "";
        if (network.security) {
            const value = window.prompt(`Contraseña de ${network.ssid}:`);
            if (value === null) return;
            networkPassword = value;
            if (!networkPassword) return;
        }
        void addNetwork(network.ssid, networkPassword, false);
    }

    function saveManual() {
        const targetSsid = ssid.trim();
        if (!targetSsid) {
            setError("Falta el SSID.");
            return;
        }
        void addNetwork(targetSsid, password, hidden).then((ok) => {
            if (!ok) return;
            setSsid("");
            setPassword("");
            setHidden(false);
        });
    }

    const saved = state.saved || [];
    const networks = state.networks || [];

    return (
        <DialogEx tag="usbWifi" open={open} onClose={onClose} maxWidth="sm" fullWidth>
            <AppBar position="relative">
                <Toolbar variant="dense">
                    <IconButtonEx tooltip="Back" edge="start" color="inherit" aria-label="back" onClick={onClose}>
                        <ArrowBackIcon />
                    </IconButtonEx>
                    <Typography variant="h6" noWrap sx={{ marginLeft: 2, flex: 1 }}>
                        USB Wi-Fi{state.device ? ` (${state.device})` : ""}
                    </Typography>
                    <Button color="inherit" disabled={busy} onClick={() => { void load(); }}>
                        Scan
                    </Button>
                </Toolbar>
            </AppBar>
            <div style={{ padding: 16, display: "flex", flexDirection: "column", gap: 12, maxHeight: "75vh", overflowY: "auto" }}>
                <Typography variant="body2" color="text.secondary">
                    {state.present
                        ? `Connected: ${state.connected || "none"}`
                        : "USB Wi-Fi adapter not present."}
                </Typography>
                {message && <Typography variant="caption" color="text.secondary">{message}</Typography>}
                {error && <Typography variant="caption" color="error">{error}</Typography>}
                <Divider />
                <Typography variant="overline" color="text.secondary">Registered networks</Typography>
                {saved.length === 0 && (
                    <Typography variant="body2" color="text.secondary">No registered networks.</Typography>
                )}
                {saved.map((name) => (
                    <div key={name} style={{ display: "flex", alignItems: "center", gap: 8 }}>
                        <Typography variant="body2" style={{ flex: 1, overflowWrap: "anywhere" }}>{name}</Typography>
                        <Button size="small" disabled={busy} onClick={() => { void removeNetwork(name); }}>Remove</Button>
                    </div>
                ))}
                <Divider />
                <Typography variant="overline" color="text.secondary">Visible networks</Typography>
                {!state.present && (
                    <Typography variant="body2" color="text.secondary">Connect the USB adapter and retry.</Typography>
                )}
                {state.present && networks.length === 0 && (
                    <Typography variant="body2" color="text.secondary">No visible networks.</Typography>
                )}
                {networks.map((network) => (
                    <div key={network.ssid} style={{ display: "flex", alignItems: "center", gap: 8 }}>
                        <div style={{ flex: 1, minWidth: 0 }}>
                            <Typography variant="body2" style={{ overflowWrap: "anywhere" }}>{network.ssid}</Typography>
                            <Typography variant="caption" color="text.secondary">
                                {network.signal}% · {network.security || "open"}
                            </Typography>
                        </div>
                        <Button
                            size="small"
                            disabled={busy || network.saved}
                            onClick={() => register(network)}
                        >
                            {network.saved ? "Registered" : "Register"}
                        </Button>
                    </div>
                ))}
                <Divider />
                <Typography variant="overline" color="text.secondary">Register manually</Typography>
                <TextField
                    size="small"
                    label="SSID"
                    value={ssid}
                    onChange={(event) => setSsid(event.target.value)}
                    inputProps={{ maxLength: 32 }}
                />
                <TextField
                    size="small"
                    type="password"
                    label="Password (empty for open network)"
                    value={password}
                    onChange={(event) => setPassword(event.target.value)}
                    inputProps={{ maxLength: 63 }}
                />
                <FormControlLabel
                    control={<Checkbox checked={hidden} onChange={(event) => setHidden(event.target.checked)} />}
                    label="Hidden network"
                />
                <div>
                    <Button variant="contained" disabled={busy} onClick={saveManual}>Save & connect</Button>
                </div>
            </div>
        </DialogEx>
    );
}
