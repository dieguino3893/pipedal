import React from 'react';
import Button from '@mui/material/Button';
import DialogActions from '@mui/material/DialogActions';
import DialogContent from '@mui/material/DialogContent';
import DialogTitle from '@mui/material/DialogTitle';
import Typography from '@mui/material/Typography';
import DialogEx from './DialogEx';

export interface KeyboardShortcutsDialogProps {
    open: boolean;
    onClose: () => void;
}

const shortcuts: [string, string][] = [
    ["Page Up", "Previous preset"],
    ["Page Down", "Next preset"],
    ["Shift + Page Up", "Previous bank"],
    ["Shift + Page Down", "Next bank"],
    ["1 - 6", "Select scene"],
    ["Ctrl + S / Cmd + S", "Save preset"]
];

export default function KeyboardShortcutsDialog(props: KeyboardShortcutsDialogProps) {
    return (
        <DialogEx tag="keyboardShortcuts" open={props.open} onClose={() => props.onClose()} onEnterKey={() => props.onClose()}>
            <DialogTitle>Keyboard shortcuts</DialogTitle>
            <DialogContent>
                <div style={{ display: "grid", gridTemplateColumns: "max-content 1fr", columnGap: 24, rowGap: 8, minWidth: 300 }}>
                    {shortcuts.map(([keys, action]) => (
                        <React.Fragment key={keys}>
                            <Typography variant="body2" style={{ fontWeight: 700 }}>{keys}</Typography>
                            <Typography variant="body2">{action}</Typography>
                        </React.Fragment>
                    ))}
                </div>
            </DialogContent>
            <DialogActions>
                <Button variant="dialogPrimary" onClick={() => props.onClose()} autoFocus>OK</Button>
            </DialogActions>
        </DialogEx>
    );
}
