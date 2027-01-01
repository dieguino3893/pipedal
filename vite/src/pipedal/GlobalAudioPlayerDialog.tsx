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

import { useEffect, useRef, useState } from "react";
import AppBar from "@mui/material/AppBar";
import Button from "@mui/material/Button";
import Slider from "@mui/material/Slider";
import Toolbar from "@mui/material/Toolbar";
import Typography from "@mui/material/Typography";
import Select from "@mui/material/Select";
import MenuItem from "@mui/material/MenuItem";
import Tabs from "@mui/material/Tabs";
import Tab from "@mui/material/Tab";
import TextField from "@mui/material/TextField";
import CircularProgress from "@mui/material/CircularProgress";
import ArrowBackIcon from "@mui/icons-material/ArrowBack";
import PlayArrowIcon from "@mui/icons-material/PlayArrow";
import PauseIcon from "@mui/icons-material/Pause";
import StopIcon from "@mui/icons-material/Stop";
import RefreshIcon from "@mui/icons-material/Refresh";
import DialogEx from "./DialogEx";
import IconButtonEx from "./IconButtonEx";
import { PiPedalModelFactory, GlobalPlayerState } from "./PiPedalModel";
import { extraFetch } from "./ExtraFeaturesApi";

interface GlobalAudioPlayerDialogProps {
    open: boolean;
    onClose: () => void;
}

interface YouTubeMusicResult {
    id: string;
    title: string;
    canal: string;
    dur: number;
}

interface YouTubeMusicSearchResponse {
    results?: YouTubeMusicResult[];
    error?: string;
}

const EMPTY_PLAYER_STATE: GlobalPlayerState = {
    file: "", loaded: false, playing: false, loading: false, streaming: false,
    position: 0, duration: 0, volume_db: 0, error: ""
};

function formatTime(seconds: number): string {
    if (!isFinite(seconds) || seconds < 0) return "0:00";
    const total = Math.floor(seconds);
    const minutes = Math.floor(total / 60);
    const remaining = total % 60;
    return `${minutes}:${String(remaining).padStart(2, "0")}`;
}

function baseName(path: string): string {
    if (!path) return "";
    const index = Math.max(path.lastIndexOf("/"), path.lastIndexOf("\\"));
    return index >= 0 ? path.substring(index + 1) : path;
}

function formatDb(value: number): string {
    const rounded = Math.round(value * 10) / 10;
    return `${rounded > 0 ? "+" : ""}${rounded.toFixed(1)} dB`;
}

export default function GlobalAudioPlayerDialog(props: GlobalAudioPlayerDialogProps) {
    const { open, onClose } = props;
    const model = PiPedalModelFactory.getInstance();
    const [files, setFiles] = useState<string[]>([]);
    const [selectedFile, setSelectedFile] = useState<string>("");
    const [player, setPlayer] = useState<GlobalPlayerState>(EMPTY_PLAYER_STATE);
    const [volumeDb, setVolumeDb] = useState<number>(0);
    const [seekValue, setSeekValue] = useState<number>(0);
    const [error, setError] = useState<string>("");
    const [loadingFiles, setLoadingFiles] = useState<boolean>(false);
    const [tab, setTab] = useState<number>(0);
    const [query, setQuery] = useState<string>("");
    const [searching, setSearching] = useState<boolean>(false);
    const [searchError, setSearchError] = useState<string>("");
    const [results, setResults] = useState<YouTubeMusicResult[]>([]);
    const [startingStreamId, setStartingStreamId] = useState<string>("");
    const volumeDragging = useRef<boolean>(false);
    const seeking = useRef<boolean>(false);
    const startingStream = useRef<boolean>(false);

    async function refreshFiles() {
        setLoadingFiles(true);
        try {
            const result = await model.getGlobalAudioFiles();
            setFiles(result);
            setSelectedFile((current) => {
                if (current && result.includes(current)) return current;
                return result.length > 0 ? result[0] : "";
            });
            setError("");
        } catch (err) {
            setError(String(err));
        } finally {
            setLoadingFiles(false);
        }
    }

    async function refreshState() {
        try {
            const state = await model.getGlobalAudioPlayerState();
            setPlayer(state);
            if (!volumeDragging.current) {
                setVolumeDb(state.volume_db);
            }
            if (!seeking.current) {
                setSeekValue(state.position);
            }
        } catch (err) {
            setError(String(err));
        }
    }

    useEffect(() => {
        if (!open) return;
        refreshFiles();
        let cancelled = false;
        let timer = 0;
        const tick = async () => {
            try {
                const state = await model.getGlobalAudioPlayerState();
                if (cancelled || startingStream.current) return;
                setPlayer(state);
                if (!volumeDragging.current) setVolumeDb(state.volume_db);
                if (!seeking.current) setSeekValue(state.position);
            } catch (err) {
                if (!cancelled) setError(String(err));
            } finally {
                if (!cancelled) timer = window.setTimeout(tick, 400);
            }
        };
        tick();
        return () => {
            cancelled = true;
            window.clearTimeout(timer);
        };
        // eslint-disable-next-line react-hooks/exhaustive-deps
    }, [open]);

    async function loadSelected() {
        if (!selectedFile) return;
        try {
            setError("");
            setPlayer({ ...EMPTY_PLAYER_STATE, loading: true, file: selectedFile });
            setSeekValue(0);
            await model.loadGlobalAudioFile(selectedFile);
        } catch (err) {
            setError(String(err));
        }
    }

    async function searchYouTubeMusic() {
        const text = query.trim();
        if (!text || searching) return;
        setSearching(true);
        setSearchError("");
        setResults([]);
        try {
            const response = await extraFetch<YouTubeMusicSearchResponse>(`/api/extra/youtube/music/search?q=${encodeURIComponent(text)}`);
            if (response.error) throw new Error(response.error);
            const items = response.results || [];
            setResults(items);
            if (items.length === 0) setSearchError("No results.");
        } catch (err) {
            setSearchError(String(err));
        } finally {
            setSearching(false);
        }
    }

    async function playYouTubeMusic(item: YouTubeMusicResult) {
        setError("");
        setSearchError("");
        startingStream.current = true;
        setStartingStreamId(item.id);
        setPlayer({ ...EMPTY_PLAYER_STATE, loading: true, streaming: true, file: item.title, duration: item.dur || 0 });
        setSeekValue(0);
        try {
            await model.playYouTubeMusic(item.id, item.title, item.dur || 0);
        } catch (err) {
            setError(String(err));
            setPlayer(EMPTY_PLAYER_STATE);
        } finally {
            startingStream.current = false;
            setStartingStreamId("");
            await refreshState();
        }
    }

    async function togglePlay() {
        try {
            setError("");
            if (player.playing) await model.pauseGlobalAudio();
            else await model.playGlobalAudio();
            await refreshState();
        } catch (err) {
            setError(String(err));
        }
    }

    async function stop() {
        try {
            setError("");
            await model.stopGlobalAudio();
            await refreshState();
        } catch (err) {
            setError(String(err));
        }
    }

    async function commitVolume(value: number) {
        volumeDragging.current = false;
        try {
            await model.setGlobalAudioVolume(value);
        } catch (err) {
            setError(String(err));
        }
    }

    async function commitSeek(value: number) {
        seeking.current = false;
        try {
            await model.seekGlobalAudio(value);
            await refreshState();
        } catch (err) {
            setError(String(err));
        }
    }

    const shownError = error || player.error;
    return (
        <DialogEx tag="globalAudioPlayer" open={open} onClose={onClose} maxWidth="sm" fullWidth>
            <AppBar position="relative">
                <Toolbar variant="dense">
                    <IconButtonEx tooltip="Back" edge="start" color="inherit" aria-label="back" onClick={onClose}>
                        <ArrowBackIcon />
                    </IconButtonEx>
                    <Typography variant="h6" noWrap sx={{ marginLeft: 2, flex: 1 }}>
                        Audio player
                    </Typography>
                </Toolbar>
            </AppBar>
            <div style={{ padding: 16, display: "flex", flexDirection: "column", gap: 14, maxHeight: "70vh", overflowY: "auto" }}>
                <Typography variant="caption" color="text.secondary">
                    Plays independently of the current preset.
                </Typography>
                <Tabs value={tab} onChange={(_, value) => setTab(value as number)} variant="fullWidth" aria-label="Audio player source">
                    <Tab label="Tracks" sx={{ minHeight: 36, textTransform: "none" }} />
                    <Tab label="YouTube Music" sx={{ minHeight: 36, textTransform: "none" }} />
                </Tabs>
                {tab === 0 && (
                    <>
                        <div style={{ display: "flex", gap: 8, alignItems: "center" }}>
                            <Select
                                size="small"
                                fullWidth
                                value={selectedFile}
                                displayEmpty
                                onChange={(event) => { setSelectedFile(event.target.value as string); }}
                                inputProps={{ "aria-label": "Audio file" }}
                                disabled={files.length === 0}
                            >
                                {files.length === 0 && (
                                    <MenuItem value="">No audio files found</MenuItem>
                                )}
                                {files.map((file) => (
                                    <MenuItem key={file} value={file}>{file}</MenuItem>
                                ))}
                            </Select>
                            <IconButtonEx
                                tooltip="Refresh file list"
                                aria-label="Refresh file list"
                                onClick={() => { void refreshFiles(); }}
                                disabled={loadingFiles}
                            >
                                <RefreshIcon />
                            </IconButtonEx>
                            <Button
                                variant="contained"
                                disabled={!selectedFile || player.loading}
                                onClick={() => { void loadSelected(); }}
                                style={{ whiteSpace: "nowrap", flexShrink: 0 }}
                            >
                                Load and play
                            </Button>
                        </div>
                        {files.length === 0 && !loadingFiles && (
                            <Typography variant="caption" color="text.secondary">
                                No audio files found. Use “Download songs” to add audio files to Tracks.
                            </Typography>
                        )}
                    </>
                )}
                {tab === 1 && (
                    <>
                        <div style={{ display: "flex", gap: 8, alignItems: "center" }}>
                            <TextField
                                size="small"
                                fullWidth
                                placeholder="Search song on YouTube Music…"
                                value={query}
                                onChange={(event) => setQuery(event.target.value)}
                                onKeyDown={(event) => {
                                    if (event.key === "Enter") {
                                        event.preventDefault();
                                        void searchYouTubeMusic();
                                    }
                                }}
                                inputProps={{ "aria-label": "YouTube Music search" }}
                            />
                            <Button
                                variant="contained"
                                disabled={searching || query.trim() === ""}
                                onClick={() => { void searchYouTubeMusic(); }}
                                style={{ whiteSpace: "nowrap", flexShrink: 0 }}
                            >
                                {searching ? <CircularProgress size={16} /> : "Search"}
                            </Button>
                        </div>
                        {searchError && (
                            <Typography variant="caption" color="text.secondary" role="status">
                                {searchError}
                            </Typography>
                        )}
                        <div style={{ display: "flex", flexDirection: "column", maxHeight: 190, overflowY: "auto" }}>
                            {results.map((item) => (
                                <div key={item.id} style={{
                                    display: "flex", alignItems: "center", gap: 10,
                                    paddingTop: 8, paddingBottom: 8,
                                    borderTop: "1px solid rgba(128,128,128,0.25)"
                                }}>
                                    <div style={{ flex: "1 1 auto", minWidth: 0 }}>
                                        <Typography variant="body2" style={{ overflowWrap: "anywhere" }}>{item.title}</Typography>
                                        <Typography variant="caption" color="text.secondary">
                                            {item.canal}{item.dur ? ` · ${formatTime(item.dur)}` : ""}
                                        </Typography>
                                    </div>
                                    <Button
                                        size="small"
                                        variant="contained"
                                        disabled={startingStreamId !== ""}
                                        onClick={() => { void playYouTubeMusic(item); }}
                                        style={{ whiteSpace: "nowrap", flexShrink: 0 }}
                                    >
                                        {startingStreamId === item.id ? <CircularProgress size={16} /> : "Play"}
                                    </Button>
                                </div>
                            ))}
                        </div>
                    </>
                )}

                <div style={{
                    display: "flex", alignItems: "center", gap: 10,
                    borderTop: "1px solid rgba(128,128,128,0.3)", paddingTop: 12
                }}>
                    <IconButtonEx
                        tooltip={player.playing ? "Pause" : "Play"}
                        aria-label={player.playing ? "Pause" : "Play"}
                        onClick={() => { void togglePlay(); }}
                        disabled={!player.loaded && !player.playing}
                        size="large"
                        color="primary"
                    >
                        {player.playing ? <PauseIcon /> : <PlayArrowIcon />}
                    </IconButtonEx>
                    <IconButtonEx
                        tooltip="Stop"
                        aria-label="Stop"
                        onClick={() => { void stop(); }}
                        disabled={!player.loaded && !player.playing}
                        size="large"
                    >
                        <StopIcon />
                    </IconButtonEx>
                    <div style={{ flex: "1 1 auto", minWidth: 0 }}>
                        <Typography variant="body2" noWrap>
                            {player.loading ? "Loading…" : (baseName(player.file) || "No file loaded")}
                        </Typography>
                        <Typography variant="caption" color="text.secondary">
                            {player.streaming ? "YouTube Music · " : ""}
                            {player.playing ? "Playing" : (player.loaded && player.position > 0.001 ? "Paused" : "Stopped")}
                        </Typography>
                    </div>
                </div>

                <div>
                    <Slider
                        aria-label="Playback position"
                        value={Math.min(seekValue, player.duration > 0 ? player.duration : seekValue)}
                        min={0}
                        max={player.duration > 0 ? player.duration : 1}
                        step={0.1}
                        disabled={!player.loaded || player.duration <= 0}
                        onChange={(_, value) => {
                            seeking.current = true;
                            setSeekValue(value as number);
                        }}
                        onChangeCommitted={(_, value) => { void commitSeek(value as number); }}
                    />
                    <div style={{ display: "flex", justifyContent: "space-between" }}>
                        <Typography variant="caption" color="text.secondary">{formatTime(seekValue)}</Typography>
                        <Typography variant="caption" color="text.secondary">{formatTime(player.duration)}</Typography>
                    </div>
                </div>

                <div style={{ display: "flex", alignItems: "center", gap: 12 }}>
                    <Typography variant="caption" style={{ minWidth: 48 }}>Volume</Typography>
                    <Slider
                        aria-label="Player volume"
                        value={volumeDb}
                        min={-60}
                        max={12}
                        step={0.5}
                        onChange={(_, value) => {
                            const db = value as number;
                            volumeDragging.current = true;
                            setVolumeDb(db);
                            void model.setGlobalAudioVolume(db).catch(err => setError(String(err)));
                        }}
                        onChangeCommitted={(_, value) => { void commitVolume(value as number); }}
                        sx={{ flex: "1 1 auto" }}
                    />
                    <Typography variant="caption" style={{ minWidth: 64, textAlign: "right", fontVariantNumeric: "tabular-nums" }}>
                        {formatDb(volumeDb)}
                    </Typography>
                </div>

                {shownError && (
                    <Typography variant="caption" color="error" role="alert" style={{ overflowWrap: "anywhere" }}>
                        {shownError}
                    </Typography>
                )}
            </div>
        </DialogEx>
    );
}
