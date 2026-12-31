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
import IconButtonEx from "./IconButtonEx";
import Popover from "@mui/material/Popover";
import Slider from "@mui/material/Slider";
import Typography from "@mui/material/Typography";
import VolumeUpIcon from "@mui/icons-material/VolumeUp";
import useMediaQuery from "@mui/material/useMediaQuery";
import { PiPedalModelFactory, GlobalOutputVolumeState } from "./PiPedalModel";

const MIN_DB = -60;
const MAX_DB = 12;

function formatDb(value: number): string {
    if (value <= MIN_DB) return "-inf dB";
    const rounded = Math.round(value * 10) / 10;
    return `${rounded > 0 ? "+" : ""}${rounded.toFixed(1)} dB`;
}

interface VolumeSliderProps {
    label: string;
    value: number;
    compact: boolean;
    onChange: (value: number) => void;
    onCommit: (value: number) => void;
}

function VolumeSlider(props: VolumeSliderProps) {
    const { label, value, compact, onChange, onCommit } = props;
    return (
        <div style={{
            display: "flex", alignItems: "center", gap: compact ? 8 : 4,
            flex: compact ? "1 1 auto" : "0 0 auto"
        }}>
            <Typography variant="caption" style={{ color: "white", opacity: 0.85, minWidth: compact ? 44 : 30 }}>
                {label}
            </Typography>
            <Slider
                aria-label={`${label} output volume`}
                value={value}
                min={MIN_DB}
                max={MAX_DB}
                step={0.5}
                size="small"
                valueLabelDisplay="auto"
                valueLabelFormat={(v) => formatDb(v as number)}
                onChange={(_, v) => onChange(v as number)}
                onChangeCommitted={(_, v) => onCommit(v as number)}
                sx={{
                    width: compact ? undefined : 84,
                    flex: compact ? "1 1 auto" : undefined,
                    color: "white",
                    marginLeft: compact ? 0 : 0.5,
                    marginRight: compact ? 0 : 0.5
                }}
            />
            <Typography
                variant="caption"
                style={{
                    color: "white", opacity: 0.85, minWidth: 54, textAlign: "right",
                    fontVariantNumeric: "tabular-nums"
                }}
            >
                {formatDb(value)}
            </Typography>
        </div>
    );
}

export default function HeaderVolumeControls() {
    const model = PiPedalModelFactory.getInstance();
    const compact = useMediaQuery("(max-width: 900px)");
    const [volume, setVolume] = useState<GlobalOutputVolumeState>(() => model.globalOutputVolume.get());
    const [anchorEl, setAnchorEl] = useState<HTMLElement | null>(null);

    useEffect(() => {
        const handler = (value: GlobalOutputVolumeState) => {
            setVolume({ main_volume_db: value.main_volume_db, aux_volume_db: value.aux_volume_db });
        };
        model.globalOutputVolume.addOnChangedHandler(handler);
        setVolume(model.globalOutputVolume.get());
        return () => {
            model.globalOutputVolume.removeOnChangedHandler(handler);
        };
    }, [model]);

    function preview(mainDb: number, auxDb: number) {
        setVolume({ main_volume_db: mainDb, aux_volume_db: auxDb });
        model.previewGlobalOutputVolume(mainDb, auxDb);
    }
    function commit(mainDb: number, auxDb: number) {
        setVolume({ main_volume_db: mainDb, aux_volume_db: auxDb });
        model.setGlobalOutputVolume(mainDb, auxDb);
    }

    if (compact) {
        return (
            <>
                <IconButtonEx
                    tooltip="Main and Aux output volume"
                    aria-label="Main and Aux output volume"
                    color="inherit"
                    onClick={(event) => { setAnchorEl(event.currentTarget); }}
                    size="large"
                >
                    <VolumeUpIcon style={{ opacity: 0.75 }} />
                </IconButtonEx>
                <Popover
                    open={anchorEl !== null}
                    anchorEl={anchorEl}
                    onClose={() => { setAnchorEl(null); }}
                    anchorOrigin={{ vertical: "bottom", horizontal: "right" }}
                    transformOrigin={{ vertical: "top", horizontal: "right" }}
                >
                    <div style={{
                        padding: 16, display: "flex", flexDirection: "column", gap: 18, minWidth: 260
                    }}>
                        <VolumeSlider
                            label="Main"
                            value={volume.main_volume_db}
                            compact={true}
                            onChange={(value) => preview(value, volume.aux_volume_db)}
                            onCommit={(value) => commit(value, volume.aux_volume_db)}
                        />
                        <VolumeSlider
                            label="Aux"
                            value={volume.aux_volume_db}
                            compact={true}
                            onChange={(value) => preview(volume.main_volume_db, value)}
                            onCommit={(value) => commit(volume.main_volume_db, value)}
                        />
                    </div>
                </Popover>
            </>
        );
    }

    return (
        <div role="group" aria-label="Global output volume" style={{
            display: "flex", alignItems: "center", gap: 12,
            flex: "0 0 auto", marginRight: 8
        }}>
            <VolumeSlider
                label="Main"
                value={volume.main_volume_db}
                compact={false}
                onChange={(value) => preview(value, volume.aux_volume_db)}
                onCommit={(value) => commit(value, volume.aux_volume_db)}
            />
            <VolumeSlider
                label="Aux"
                value={volume.aux_volume_db}
                compact={false}
                onChange={(value) => preview(volume.main_volume_db, value)}
                onCommit={(value) => commit(volume.main_volume_db, value)}
            />
        </div>
    );
}
