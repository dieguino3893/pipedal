import { useState } from "react";
import AppBar from "@mui/material/AppBar";
import Button from "@mui/material/Button";
import CircularProgress from "@mui/material/CircularProgress";
import TextField from "@mui/material/TextField";
import Toolbar from "@mui/material/Toolbar";
import Typography from "@mui/material/Typography";
import ArrowBackIcon from "@mui/icons-material/ArrowBack";
import DialogEx from "./DialogEx";
import IconButtonEx from "./IconButtonEx";
import { extraFetch } from "./ExtraFeaturesApi";

interface YouTubeDialogProps {
    open: boolean;
    onClose: () => void;
}

interface YouTubeResult {
    id: string;
    title: string;
    canal: string;
    dur: number;
}

interface SearchResponse {
    results?: YouTubeResult[];
    error?: string;
}

interface DownloadResponse {
    file?: string;
    name?: string;
    error?: string;
}

function formatDuration(seconds: number): string {
    if (!seconds) return "";
    const minutes = Math.floor(seconds / 60);
    const remaining = String(seconds % 60).padStart(2, "0");
    return `${minutes}:${remaining}`;
}

export default function YouTubeDialog(props: YouTubeDialogProps) {
    const { open, onClose } = props;
    const [query, setQuery] = useState("");
    const [results, setResults] = useState<YouTubeResult[]>([]);
    const [searching, setSearching] = useState(false);
    const [status, setStatus] = useState("");
    const [downloads, setDownloads] = useState<Record<string, string>>({});

    async function search() {
        const text = query.trim();
        if (!text || searching) return;
        setSearching(true);
        setStatus("Buscando…");
        setResults([]);
        try {
            const response = await extraFetch<SearchResponse>(`/api/extra/youtube/search?q=${encodeURIComponent(text)}`);
            if (response.error) throw new Error(response.error);
            setResults(response.results || []);
            setStatus(response.results && response.results.length ? "" : "Sin resultados.");
        } catch (error) {
            setStatus(`Error: ${String(error)}`);
        } finally {
            setSearching(false);
        }
    }

    async function download(video: YouTubeResult) {
        setDownloads((current) => ({ ...current, [video.id]: "Downloading…" }));
        try {
            const response = await extraFetch<DownloadResponse>(`/api/extra/youtube/download?id=${encodeURIComponent(video.id)}`);
            if (response.error) throw new Error(response.error);
            setDownloads((current) => ({ ...current, [video.id]: `Saved: ${response.name || ""}` }));
        } catch (error) {
            setDownloads((current) => ({ ...current, [video.id]: `Retry (${String(error)})` }));
        }
    }

    return (
        <DialogEx tag="youtube" open={open} onClose={onClose} maxWidth="sm" fullWidth>
            <AppBar position="relative">
                <Toolbar variant="dense">
                    <IconButtonEx tooltip="Back" edge="start" color="inherit" aria-label="back" onClick={onClose}>
                        <ArrowBackIcon />
                    </IconButtonEx>
                    <Typography variant="h6" noWrap sx={{ marginLeft: 2, flex: 1 }}>
                        Download songs
                    </Typography>
                </Toolbar>
            </AppBar>
            <div style={{ padding: 16, display: "flex", flexDirection: "column", gap: 12, maxHeight: "70vh", overflowY: "auto" }}>
                <div style={{ display: "flex", gap: 8 }}>
                    <TextField
                        size="small"
                        fullWidth
                        placeholder="Search song on YouTube…"
                        value={query}
                        onChange={(event) => setQuery(event.target.value)}
                        onKeyDown={(event) => {
                            if (event.key === "Enter") {
                                event.preventDefault();
                                void search();
                            }
                        }}
                    />
                    <Button variant="contained" disabled={searching || query.trim() === ""} onClick={() => { void search(); }}>
                        Search
                    </Button>
                </div>
                {status && (
                    <Typography variant="caption" color="text.secondary">{status}</Typography>
                )}
                {results.map((item) => {
                    const downloadStatus = downloads[item.id];
                    const downloading = downloadStatus === "Downloading…";
                    const saved = downloadStatus?.startsWith("Saved:");
                    return (
                        <div key={item.id} style={{ display: "flex", alignItems: "center", gap: 12, borderTop: "1px solid rgba(128,128,128,0.3)", paddingTop: 10 }}>
                            <div style={{ flex: "1 1 auto", minWidth: 0 }}>
                                <Typography variant="body2" style={{ overflowWrap: "anywhere" }}>{item.title}</Typography>
                                <Typography variant="caption" color="text.secondary">
                                    {item.canal}{item.dur ? ` · ${formatDuration(item.dur)}` : ""}
                                </Typography>
                            </div>
                            <Button
                                size="small"
                                variant={saved ? "outlined" : "contained"}
                                disabled={downloading || saved}
                                onClick={() => { void download(item); }}
                            >
                                {downloading ? <CircularProgress size={16} /> : (saved ? "Saved" : (downloadStatus ? "Retry" : "Download MP3"))}
                            </Button>
                        </div>
                    );
                })}
                {Object.values(downloads).some((value) => value.startsWith("Retry")) && (
                    <Typography variant="caption" color="error">
                        {Object.values(downloads).find((value) => value.startsWith("Retry"))}
                    </Typography>
                )}
            </div>
        </DialogEx>
    );
}
