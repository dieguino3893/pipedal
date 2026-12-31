import { useEffect, useRef, useState } from "react";
import AppBar from "@mui/material/AppBar";
import Button from "@mui/material/Button";
import CircularProgress from "@mui/material/CircularProgress";
import MenuItem from "@mui/material/MenuItem";
import Paper from "@mui/material/Paper";
import Select from "@mui/material/Select";
import TextField from "@mui/material/TextField";
import Toolbar from "@mui/material/Toolbar";
import Typography from "@mui/material/Typography";
import useTheme from "@mui/material/styles/useTheme";
import ArrowBackIcon from "@mui/icons-material/ArrowBack";
import SendIcon from "@mui/icons-material/Send";
import DialogEx from "./DialogEx";
import IconButtonEx from "./IconButtonEx";
import { extraFetch } from "./ExtraFeaturesApi";

interface AiChatDialogProps {
    open: boolean;
    onClose: () => void;
}

interface ChatSummary {
    id: string;
    title: string;
    updated: string;
    n: number;
}

interface ChatMessage {
    role: string;
    content: string;
    meta?: string;
}

interface ChatRecord {
    id: string;
    title: string;
    messages: ChatMessage[];
}

interface ChatResponse {
    answer?: string;
    meta?: string;
    chat_id?: string;
    error?: string;
}

async function fetchChatList(): Promise<ChatSummary[]> {
    const data = await extraFetch<ChatSummary[]>("/api/extra/ai/chats");
    if (!Array.isArray(data)) throw new Error("Invalid chat list");
    return data;
}

export default function AiChatDialog(props: AiChatDialogProps) {
    const { open, onClose } = props;
    const [chats, setChats] = useState<ChatSummary[]>([]);
    const [chatId, setChatId] = useState("");
    const [messages, setMessages] = useState<ChatMessage[]>([]);
    const [input, setInput] = useState("");
    const [busy, setBusy] = useState(false);
    const endRef = useRef<HTMLDivElement | null>(null);
    const theme = useTheme();

    async function loadChat(id: string) {
        if (!id) {
            setChatId("");
            setMessages([]);
            return;
        }
        try {
            const chat = await extraFetch<ChatRecord>(`/api/extra/ai/chats/${encodeURIComponent(id)}`);
            if (!chat.id) throw new Error("Chat not found");
            setChatId(chat.id);
            setMessages(chat.messages || []);
        } catch {
            setChatId("");
            setMessages([]);
        }
    }

    async function refreshChats() {
        try {
            const list = await fetchChatList();
            setChats(list);
            return list;
        } catch {
            setChats([]);
            return [];
        }
    }

    useEffect(() => {
        if (!open) return;
        let cancelled = false;
        (async () => {
            const list = await fetchChatList();
            if (cancelled) return;
            setChats(list);
            if (list.length > 0) {
                await loadChat(list[0].id);
            } else {
                setChatId("");
                setMessages([]);
            }
        })();
        return () => { cancelled = true; };
    }, [open]);

    useEffect(() => {
        endRef.current?.scrollIntoView({ block: "end" });
    }, [messages, busy]);

    async function sendMessage() {
        const question = input.trim();
        if (!question || busy) return;
        const history = messages.slice(-4).map((m) => ({ role: m.role, content: m.content }));
        const userMessage: ChatMessage = { role: "user", content: question };
        setMessages((current) => [...current, userMessage]);
        setInput("");
        setBusy(true);
        try {
            const response = await extraFetch<ChatResponse>("/api/extra/ai/chat", {
                question,
                history,
                chat_id: chatId,
            });
            if (response.error) throw new Error(response.error);
            setMessages((current) => [...current, {
                role: "assistant",
                content: response.answer || "⚠️ El agente no devolvió texto.",
                meta: response.meta,
            }]);
            if (response.chat_id) setChatId(response.chat_id);
            await refreshChats();
        } catch (error) {
            setMessages((current) => [...current, {
                role: "assistant",
                content: `⚠️ ${String(error)}`,
                meta: "error",
            }]);
        } finally {
            setBusy(false);
        }
    }

    return (
        <DialogEx tag="aiChat" fullScreen open={open} onClose={onClose} style={{ userSelect: "none" }}>
            <div style={{ display: "flex", flexDirection: "column", height: "100%", minHeight: 0 }}>
                <AppBar position="relative">
                    <Toolbar variant="dense">
                        <IconButtonEx tooltip="Back" edge="start" color="inherit" aria-label="back" onClick={onClose}>
                            <ArrowBackIcon />
                        </IconButtonEx>
                        <Typography variant="h6" noWrap sx={{ marginLeft: 2, flex: 1 }}>
                            PedalPi-AI
                        </Typography>
                        <Select
                            size="small"
                            value={chatId}
                            onChange={(event) => { void loadChat(String(event.target.value)); }}
                            sx={{ maxWidth: 220, marginRight: 1, color: "inherit" }}
                        >
                            <MenuItem value=""><em>New chat</em></MenuItem>
                            {chats.map((chat) => (
                                <MenuItem key={chat.id} value={chat.id}>{chat.title}</MenuItem>
                            ))}
                        </Select>
                        <Button color="inherit" onClick={() => { setChatId(""); setMessages([]); }}>
                            New chat
                        </Button>
                    </Toolbar>
                </AppBar>
                <div style={{
                    flex: "1 1 auto", overflowY: "auto", padding: 16,
                    display: "flex", flexDirection: "column", gap: 12, userSelect: "text",
                }}>
                    {messages.length === 0 && !busy && (
                        <Typography variant="body2" color="text.secondary" style={{ textAlign: "center", marginTop: 32 }}>
                            Pedile un tono, un cambio o una revisión de la pedalera.
                        </Typography>
                    )}
                    {messages.map((message, index) => {
                        const isUser = message.role === "user";
                        return (
                            <div key={index} style={{ display: "flex", justifyContent: isUser ? "flex-end" : "flex-start" }}>
                                <Paper
                                    elevation={0}
                                    style={{
                                        padding: "10px 14px",
                                        maxWidth: "84%",
                                        whiteSpace: "pre-wrap",
                                        overflowWrap: "anywhere",
                                        color: theme.palette.text.primary,
                                        backgroundColor: isUser
                                            ? (theme.palette.mode === "dark" ? "#1f1f1f" : "#e0e0e0")
                                            : (theme.palette.mode === "dark" ? "#333" : "#f5f5f5"),
                                    }}
                                >
                                    <Typography variant="body2">{message.content}</Typography>
                                    {message.meta && (
                                        <Typography variant="caption" color="text.secondary" display="block" style={{ marginTop: 6 }}>
                                            {message.meta}
                                        </Typography>
                                    )}
                                </Paper>
                            </div>
                        );
                    })}
                    {busy && (
                        <div style={{ display: "flex", alignItems: "center", gap: 8 }}>
                            <CircularProgress size={16} />
                            <Typography variant="caption" color="text.secondary">Pensando…</Typography>
                        </div>
                    )}
                    <div ref={endRef} />
                </div>
                <div style={{ padding: 12, borderTop: "1px solid rgba(128,128,128,0.35)", display: "flex", gap: 8, alignItems: "flex-end" }}>
                    <TextField
                        multiline
                        maxRows={6}
                        fullWidth
                        size="small"
                        placeholder="¿Qué querés hacer?"
                        value={input}
                        disabled={busy}
                        onChange={(event) => setInput(event.target.value)}
                        onKeyDown={(event) => {
                            if (event.key === "Enter" && !event.shiftKey) {
                                event.preventDefault();
                                void sendMessage();
                            }
                        }}
                    />
                    <IconButtonEx
                        tooltip="Send"
                        color="primary"
                        disabled={busy || input.trim() === ""}
                        onClick={() => { void sendMessage(); }}
                    >
                        <SendIcon />
                    </IconButtonEx>
                </div>
            </div>
        </DialogEx>
    );
}
