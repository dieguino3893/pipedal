// Copyright (c) 2026 Robin Davies
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of
// this software and associated documentation files (the "Software"), to deal in
// the Software without restriction, including without limitation the rights to
// use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
// the Software, and to permit persons to whom the Software is furnished to do so,
// subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
// FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
// IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
// CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

import { useEffect, useState } from "react";
import AppBar from "@mui/material/AppBar";
import Button from "@mui/material/Button";
import Select from "@mui/material/Select";
import MenuItem from "@mui/material/MenuItem";
import Toolbar from "@mui/material/Toolbar";
import useMediaQuery from "@mui/material/useMediaQuery";
import Typography from "@mui/material/Typography";
import InputLabel from "@mui/material/InputLabel";
import ArrowBackIcon from "@mui/icons-material/ArrowBack";
import DialogEx from "./DialogEx";
import IconButtonEx from "./IconButtonEx";
import { PiPedalModelFactory, PresetIndexEntry } from "./PiPedalModel";
import { BankIndexEntry } from "./Banks";
import { Snapshot } from "./Pedalboard";

interface CopySnapshotDialogProps {
    open: boolean;
    onClose: () => void;
}

function padSnapshots(snapshots: (Snapshot | null)[]): (Snapshot | null)[] {
    const result = Snapshot.cloneSnapshots(snapshots);
    for (let i = 0; i < result.length; ++i) {
        if (result[i]) {
            result[i] = new Snapshot().deserialize(result[i]);
        }
    }
    return result;
}

function slotLabel(index: number, snapshot: Snapshot | null): string {
    const value = (index + 1).toString();
    return snapshot ? `Scene ${value}: ${snapshot.name}` : `Scene ${value}: (empty)`;
}

export default function CopySnapshotDialog(props: CopySnapshotDialogProps) {
    const { open, onClose } = props;
    const model = PiPedalModelFactory.getInstance();
    const compactWidth = useMediaQuery("(max-width: 520px)");
    const shortHeight = useMediaQuery("(max-height: 500px)");

    const [banks, setBanks] = useState<BankIndexEntry[]>([]);
    const [sourceBank, setSourceBank] = useState<number>(-1);
    const [targetBank, setTargetBank] = useState<number>(-1);
    const [sourcePresets, setSourcePresets] = useState<PresetIndexEntry[]>([]);
    const [targetPresets, setTargetPresets] = useState<PresetIndexEntry[]>([]);
    const [sourcePreset, setSourcePreset] = useState<number>(-1);
    const [targetPreset, setTargetPreset] = useState<number>(-1);
    const [sourceSnapshots, setSourceSnapshots] = useState<(Snapshot | null)[]>(padSnapshots([]));
    const [targetSnapshots, setTargetSnapshots] = useState<(Snapshot | null)[]>(padSnapshots([]));
    const [sourceSlot, setSourceSlot] = useState<number>(0);
    const [targetSlot, setTargetSlot] = useState<number>(0);
    const [busy, setBusy] = useState<boolean>(false);
    const [error, setError] = useState<string>("");
    const [message, setMessage] = useState<string>("");

    useEffect(() => {
        if (!open) return;
        const bankIndex = model.banks.get();
        const selectedBank = bankIndex.selectedBank;
        const selectedPreset = model.presets.get().selectedInstanceId;
        const selectedSnapshot = model.selectedSnapshot.get();
        const slot = selectedSnapshot >= 0 && selectedSnapshot < 6 ? selectedSnapshot : 0;
        setBanks(bankIndex.entries.slice());
        setSourceBank(selectedBank);
        setTargetBank(selectedBank);
        setSourcePreset(selectedPreset);
        setTargetPreset(selectedPreset);
        setSourceSlot(slot);
        setTargetSlot(slot);
        setSourcePresets([]);
        setTargetPresets([]);
        setSourceSnapshots(padSnapshots([]));
        setTargetSnapshots(padSnapshots([]));
        setError("");
        setMessage("");
    }, [open, model]);

    useEffect(() => {
        if (!open || sourceBank < 0) return;
        let cancelled = false;
        model.requestBankPresets(sourceBank).then(list => {
            if (cancelled) return;
            setSourcePresets(list);
            setSourcePreset(current => {
                if (list.some(p => p.instanceId === current)) return current;
                if (sourceBank === model.banks.get().selectedBank && list.some(p => p.instanceId === model.presets.get().selectedInstanceId)) {
                    return model.presets.get().selectedInstanceId;
                }
                return list.length > 0 ? list[0].instanceId : -1;
            });
        }).catch(err => { if (!cancelled) setError(String(err)); });
        return () => { cancelled = true; };
    }, [open, sourceBank, model]);

    useEffect(() => {
        if (!open || targetBank < 0) return;
        let cancelled = false;
        model.requestBankPresets(targetBank).then(list => {
            if (cancelled) return;
            setTargetPresets(list);
            setTargetPreset(current => {
                if (list.some(p => p.instanceId === current)) return current;
                if (targetBank === model.banks.get().selectedBank && list.some(p => p.instanceId === model.presets.get().selectedInstanceId)) {
                    return model.presets.get().selectedInstanceId;
                }
                return list.length > 0 ? list[0].instanceId : -1;
            });
        }).catch(err => { if (!cancelled) setError(String(err)); });
        return () => { cancelled = true; };
    }, [open, targetBank, model]);

    useEffect(() => {
        if (!open || sourceBank < 0 || sourcePreset < 0) {
            setSourceSnapshots(padSnapshots([]));
            return;
        }
        let cancelled = false;
        model.requestPresetSnapshots(sourceBank, sourcePreset).then(snapshots => {
            if (cancelled) return;
            const padded = padSnapshots(snapshots);
            setSourceSnapshots(padded);
            setSourceSlot(current => {
                if (padded[current]) return current;
                const first = padded.findIndex(s => s !== null);
                return first >= 0 ? first : 0;
            });
        }).catch(err => { if (!cancelled) setError(String(err)); });
        return () => { cancelled = true; };
    }, [open, sourceBank, sourcePreset, model]);

    useEffect(() => {
        if (!open || targetBank < 0 || targetPreset < 0) {
            setTargetSnapshots(padSnapshots([]));
            return;
        }
        let cancelled = false;
        model.requestPresetSnapshots(targetBank, targetPreset).then(snapshots => {
            if (cancelled) return;
            setTargetSnapshots(padSnapshots(snapshots));
        }).catch(err => { if (!cancelled) setError(String(err)); });
        return () => { cancelled = true; };
    }, [open, targetBank, targetPreset, model]);

    async function copyScene() {
        if (!sourceSnapshots[sourceSlot] || sourcePreset < 0 || targetPreset < 0) return;
        setBusy(true);
        setError("");
        setMessage("");
        try {
            const snapshotName = sourceSnapshots[sourceSlot]?.name ?? "";
            await model.copySnapshot(
                sourceBank, sourcePreset, sourceSlot,
                targetBank, targetPreset, targetSlot);
            setMessage(`Copied “${snapshotName}” to scene ${targetSlot + 1}.`);
            const targetResult = await model.requestPresetSnapshots(targetBank, targetPreset);
            setTargetSnapshots(padSnapshots(targetResult));
            if (targetBank === model.banks.get().selectedBank && targetPreset === model.presets.get().selectedInstanceId) {
                const sourceResult = await model.requestPresetSnapshots(sourceBank, sourcePreset);
                setSourceSnapshots(padSnapshots(sourceResult));
            }
        } catch (err) {
            setError(String(err));
        } finally {
            setBusy(false);
        }
    }

    const sourceSnapshot = sourceSnapshots[sourceSlot] ?? null;
    const canCopy = !busy && sourceSnapshot !== null && sourcePreset >= 0 && targetPreset >= 0;

    return (
        <DialogEx tag="copySnapshot" open={open} onClose={onClose} maxWidth="sm" fullWidth fullScreen={shortHeight}>
            <AppBar position="relative">
                <Toolbar variant="dense">
                    <IconButtonEx tooltip="Back" edge="start" color="inherit" aria-label="back" onClick={onClose}>
                        <ArrowBackIcon />
                    </IconButtonEx>
                    <Typography variant="h6" noWrap sx={{ marginLeft: 2, flex: 1 }}>
                        {compactWidth ? "Copy scene" : "Copy scene between presets"}
                    </Typography>
                </Toolbar>
            </AppBar>
            <div style={{
                padding: shortHeight ? 10 : 16,
                display: "flex", flexDirection: "column",
                gap: shortHeight ? 8 : 14,
                maxHeight: shortHeight ? "calc(100vh - 48px)" : "70vh",
                overflowY: "auto"
            }}>
                {error && (
                    <Typography variant="caption" color="error" role="alert" style={{ overflowWrap: "anywhere" }}>
                        {error}
                    </Typography>
                )}
                {message && (
                    <Typography variant="caption" color="success.main" role="status">
                        {message}
                    </Typography>
                )}
                <div style={{
                    display: "grid",
                    gridTemplateColumns: compactWidth ? "1fr" : "1fr 1fr",
                    gap: shortHeight ? 10 : 16
                }}>
                    <div style={{ display: "flex", flexDirection: "column", gap: 10 }}>
                        <Typography variant="subtitle2">Source</Typography>
                        <div>
                            <InputLabel shrink>Bank</InputLabel>
                            <Select
                                fullWidth size="small" variant="standard"
                                value={sourceBank}
                                onChange={(event) => { setError(""); setMessage(""); setSourceBank(event.target.value as number); }}
                                inputProps={{ "aria-label": "Source bank" }}
                            >
                                {banks.map(bank => (
                                    <MenuItem key={bank.instanceId} value={bank.instanceId}>{bank.name}</MenuItem>
                                ))}
                            </Select>
                        </div>
                        <div>
                            <InputLabel shrink>Preset</InputLabel>
                            <Select
                                fullWidth size="small" variant="standard"
                                value={sourcePreset}
                                onChange={(event) => { setError(""); setMessage(""); setSourcePreset(event.target.value as number); }}
                                inputProps={{ "aria-label": "Source preset" }}
                            >
                                {sourcePresets.map(preset => (
                                    <MenuItem key={preset.instanceId} value={preset.instanceId}>{preset.name}</MenuItem>
                                ))}
                            </Select>
                        </div>
                        <div>
                            <InputLabel shrink>Scene</InputLabel>
                            <Select
                                fullWidth size="small" variant="standard"
                                value={sourceSlot}
                                onChange={(event) => { setError(""); setMessage(""); setSourceSlot(event.target.value as number); }}
                                inputProps={{ "aria-label": "Source scene" }}
                            >
                                {sourceSnapshots.map((snapshot, index) => (
                                    <MenuItem key={index} value={index} disabled={!snapshot}>
                                        {slotLabel(index, snapshot)}
                                    </MenuItem>
                                ))}
                            </Select>
                        </div>
                    </div>
                    <div style={{ display: "flex", flexDirection: "column", gap: 10 }}>
                        <Typography variant="subtitle2">Destination</Typography>
                        <div>
                            <InputLabel shrink>Bank</InputLabel>
                            <Select
                                fullWidth size="small" variant="standard"
                                value={targetBank}
                                onChange={(event) => { setError(""); setMessage(""); setTargetBank(event.target.value as number); }}
                                inputProps={{ "aria-label": "Destination bank" }}
                            >
                                {banks.map(bank => (
                                    <MenuItem key={bank.instanceId} value={bank.instanceId}>{bank.name}</MenuItem>
                                ))}
                            </Select>
                        </div>
                        <div>
                            <InputLabel shrink>Preset</InputLabel>
                            <Select
                                fullWidth size="small" variant="standard"
                                value={targetPreset}
                                onChange={(event) => { setError(""); setMessage(""); setTargetPreset(event.target.value as number); }}
                                inputProps={{ "aria-label": "Destination preset" }}
                            >
                                {targetPresets.map(preset => (
                                    <MenuItem key={preset.instanceId} value={preset.instanceId}>{preset.name}</MenuItem>
                                ))}
                            </Select>
                        </div>
                        <div>
                            <InputLabel shrink>Scene</InputLabel>
                            <Select
                                fullWidth size="small" variant="standard"
                                value={targetSlot}
                                onChange={(event) => { setError(""); setMessage(""); setTargetSlot(event.target.value as number); }}
                                inputProps={{ "aria-label": "Destination scene" }}
                            >
                                {targetSnapshots.map((snapshot, index) => (
                                    <MenuItem key={index} value={index}>
                                        {slotLabel(index, snapshot)}
                                    </MenuItem>
                                ))}
                            </Select>
                        </div>
                    </div>
                </div>
                <Typography variant="caption" color="text.secondary">
                    Both presets must have the same plugin chain. Plugin values are mapped to the matching plugins in the destination preset.
                </Typography>
                <div style={{ display: "flex", justifyContent: "flex-end", gap: 8 }}>
                    <Button variant="dialogSecondary" onClick={onClose}>Close</Button>
                    <Button variant="dialogPrimary" disabled={!canCopy} onClick={() => { void copyScene(); }}>
                        Copy scene
                    </Button>
                </div>
            </div>
        </DialogEx>
    );
}
