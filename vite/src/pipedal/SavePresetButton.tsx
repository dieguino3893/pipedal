import React from 'react';
import Button from '@mui/material/Button';
import Typography from '@mui/material/Typography';
import SaveIconOutline from '@mui/icons-material/Save';
import CheckCircleOutlineIcon from '@mui/icons-material/CheckCircleOutline';
import ToolTipEx from './ToolTipEx';

export interface SavePresetButtonProps {
    dirty: boolean;
    compact?: boolean;
    onSave: () => void;
    style?: React.CSSProperties;
}

function SavePresetButton(props: SavePresetButtonProps) {
    const { dirty, compact = false, onSave, style } = props;
    const tooltip = dirty ? "Unsaved changes. Save preset (Ctrl+S / Cmd+S)" : "All changes saved";
    return (
        <ToolTipEx title={<Typography variant="caption">{tooltip}</Typography>}>
            <span style={{ display: "inline-flex", ...style }}>
                <Button
                    variant={dirty ? "contained" : "text"}
                    color={dirty ? "warning" : "inherit"}
                    size="small"
                    startIcon={dirty ? <SaveIconOutline /> : <CheckCircleOutlineIcon />}
                    onClick={dirty ? onSave : undefined}
                    disabled={!dirty}
                    aria-label={tooltip}
                    style={{
                        textTransform: "none",
                        whiteSpace: "nowrap",
                        minWidth: compact ? 0 : undefined,
                        paddingLeft: compact ? 8 : undefined,
                        paddingRight: compact ? 8 : undefined
                    }}
                    sx={{
                        "&.Mui-disabled": { color: "inherit", opacity: 0.8 }
                    }}
                >
                    {compact ? null : (dirty ? "Save preset" : "Saved")}
                </Button>
            </span>
        </ToolTipEx>
    );
}

export default SavePresetButton;
