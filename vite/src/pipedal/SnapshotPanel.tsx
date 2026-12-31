/*
* MIT License
* 
* Copyright (c) Robin E.R. Davies
* 
* Permission is hereby granted, free of charge, to any person obtaining a copy of
* this software and associated documentation files (the "Software"), to deal in
* the Software without restriction, including without limitation the rights to
* use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
* of the Software, and to permit persons to whom the Software is furnished to do
* so, subject to the following conditions:
* 
* The above copyright notice and this permission notice shall be included in all
* copies or substantial portions of the Software.
* 
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
* AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
* OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
* SOFTWARE.
*/

import React from 'react';
import ButtonEx from './ButtonEx';
import SaveIconOutline from '@mui/icons-material/Save';
import Typography from '@mui/material/Typography';
import SnapshotButton from './SnapshotButton';
import { Pedalboard, Snapshot } from './Pedalboard';
import { PiPedalModel, PiPedalModelFactory } from './PiPedalModel';
import ResizeResponsiveComponent from './ResizeResponsiveComponent';
import { isDarkMode } from './DarkMode';

import SnapshotPropertiesDialog from './SnapshotPropertiesDialog';
import CopySnapshotDialog from './CopySnapshotDialog';
import ContentCopyIcon from '@mui/icons-material/ContentCopy';



export interface SnapshotPanelProps {
    panelHeight?: string,
    onEdit?: (snapshotIndex: number) => boolean
};

export interface SnapshotPanelState {
    snapshots: (Snapshot | null)[],
    portraitOrientation: boolean,
    collapseButtons: boolean,
    largeText: boolean,

    snapshotPropertiesDialogOpen: boolean,
    editTitle: string,
    editColor: string,
    editing: boolean,
    editId: number,
    selectedSnapshot: number,
    presetChanged: boolean,
    dragFromIndex: number,
    dragTargetIndex: number,
    copySnapshotDialogOpen: boolean

};

export default class SnapshotPanel extends ResizeResponsiveComponent<SnapshotPanelProps, SnapshotPanelState> {
    private model: PiPedalModel;

    constructor(props: SnapshotPanelProps) {
        super(props);
        this.model = PiPedalModelFactory.getInstance();
        this.state = {
            snapshots: this.getCurrentSnapshots(),
            selectedSnapshot: this.getSelectedSnapshot(),
            portraitOrientation: this.getPortraitOrientation(),
            collapseButtons: this.getCollapseButtons(),
            largeText: this.getLargeText(),

            snapshotPropertiesDialogOpen: false,
            editTitle: "",
            editColor: "",
            editing: false,
            editId: 0,
            presetChanged: this.model.presetChanged.get(),
            dragFromIndex: -1,
            dragTargetIndex: -1,
            copySnapshotDialogOpen: false

        };
        this.onPedalboardChanged = this.onPedalboardChanged.bind(this);
        this.onSelectedSnapshotChanged = this.onSelectedSnapshotChanged.bind(this);
        this.onPresetChangedChanged = this.onPresetChangedChanged.bind(this);
        this.handleSnapshotPointerMove = this.handleSnapshotPointerMove.bind(this);
        this.handleSnapshotPointerUp = this.handleSnapshotPointerUp.bind(this);
        this.handleSnapshotPointerCancel = this.handleSnapshotPointerCancel.bind(this);
    }

    private static readonly DRAG_THRESHOLD = 8;
    private dragPointerId = -1;
    private dragStartX = 0;
    private dragStartY = 0;
    private dragFromIndex = -1;
    private dragTargetIndex = -1;
    private dragging = false;
    private suppressClick = false;
    private slotRefs: (HTMLDivElement | null)[] = [null, null, null, null, null, null];

    private getNearestSlotIndex(clientX: number, clientY: number): number {
        let bestIndex = -1;
        let bestDistance = Number.POSITIVE_INFINITY;
        for (let i = 0; i < 6; ++i) {
            const element = this.slotRefs[i];
            if (!element) continue;
            const rect = element.getBoundingClientRect();
            if (rect.width === 0 || rect.height === 0) continue;
            const dx = clientX - (rect.left + rect.width / 2);
            const dy = clientY - (rect.top + rect.height / 2);
            const distance = dx * dx + dy * dy;
            if (distance < bestDistance) {
                bestDistance = distance;
                bestIndex = i;
            }
        }
        return bestIndex;
    }

    private removeDragListeners() {
        window.removeEventListener("pointermove", this.handleSnapshotPointerMove);
        window.removeEventListener("pointerup", this.handleSnapshotPointerUp);
        window.removeEventListener("pointercancel", this.handleSnapshotPointerCancel);
    }

    private resetDrag() {
        this.removeDragListeners();
        this.dragPointerId = -1;
        this.dragFromIndex = -1;
        this.dragTargetIndex = -1;
        this.dragging = false;
        if (this.state.dragFromIndex !== -1 || this.state.dragTargetIndex !== -1) {
            this.setState({ dragFromIndex: -1, dragTargetIndex: -1 });
        }
    }

    private onSnapshotPointerDown(index: number, event: React.PointerEvent<HTMLDivElement>) {
        if (event.pointerType === "mouse" && event.button !== 0) return;
        if (this.dragPointerId !== -1) return;
        if (!this.state.snapshots[index]) return;
        const target = event.target as HTMLElement | null;
        if (!target || !target.closest('[data-snapshot-tile="true"]')) return;
        this.dragPointerId = event.pointerId;
        this.dragStartX = event.clientX;
        this.dragStartY = event.clientY;
        this.dragFromIndex = index;
        this.dragTargetIndex = index;
        this.dragging = false;
        window.addEventListener("pointermove", this.handleSnapshotPointerMove, { passive: false });
        window.addEventListener("pointerup", this.handleSnapshotPointerUp);
        window.addEventListener("pointercancel", this.handleSnapshotPointerCancel);
    }

    private handleSnapshotPointerMove(event: PointerEvent) {
        if (event.pointerId !== this.dragPointerId) return;
        if (!this.dragging) {
            const dx = event.clientX - this.dragStartX;
            const dy = event.clientY - this.dragStartY;
            if (Math.hypot(dx, dy) < SnapshotPanel.DRAG_THRESHOLD) return;
            this.dragging = true;
            this.setState({ dragFromIndex: this.dragFromIndex, dragTargetIndex: this.dragTargetIndex });
        }
        event.preventDefault();
        const targetIndex = this.getNearestSlotIndex(event.clientX, event.clientY);
        if (targetIndex !== -1 && targetIndex !== this.dragTargetIndex) {
            this.dragTargetIndex = targetIndex;
            this.setState({ dragTargetIndex: targetIndex });
        }
    }

    private handleSnapshotPointerUp(event: PointerEvent) {
        if (event.pointerId !== this.dragPointerId) return;
        const wasDragging = this.dragging;
        const fromIndex = this.dragFromIndex;
        const toIndex = this.dragTargetIndex;
        if (wasDragging) {
            event.preventDefault();
            event.stopPropagation();
        }
        this.resetDrag();
        if (!wasDragging) return;
        this.suppressClick = true;
        window.setTimeout(() => { this.suppressClick = false; }, 0);
        if (fromIndex >= 0 && toIndex >= 0 && fromIndex !== toIndex) {
            this.moveSnapshot(fromIndex, toIndex);
        }
    }

    private handleSnapshotPointerCancel(event: PointerEvent) {
        if (event.pointerId !== this.dragPointerId) return;
        this.resetDrag();
    }

    private onSnapshotClickCapture(event: React.MouseEvent<HTMLDivElement>) {
        if (this.suppressClick) {
            event.preventDefault();
            event.stopPropagation();
            this.suppressClick = false;
        }
    }

    private moveSnapshot(fromIndex: number, toIndex: number) {
        const snapshots = Snapshot.cloneSnapshots(this.state.snapshots);
        if (!snapshots[fromIndex]) return;
        const moved = snapshots[fromIndex];
        snapshots[fromIndex] = snapshots[toIndex];
        snapshots[toIndex] = moved;
        let selectedSnapshot = this.state.selectedSnapshot;
        if (selectedSnapshot === fromIndex) selectedSnapshot = toIndex;
        else if (selectedSnapshot === toIndex) selectedSnapshot = fromIndex;
        this.setState({ snapshots, selectedSnapshot });
        this.model.setSnapshots(snapshots, selectedSnapshot);
    }

    getCurrentSnapshots() {
        let result: (Snapshot | null)[] = [];
        let currentSnapshots = this.model.pedalboard.get().snapshots;
        for (let i = 0; i < 6; ++i) {
            let mySnapshot = null;
            if (i < currentSnapshots.length) {
                if (currentSnapshots[i] !== null) {
                    mySnapshot = new Snapshot().deserialize(currentSnapshots[i]); // a deep clone.
                }
            }
            result.push(mySnapshot);
        }
        return result;
    }
    getSelectedSnapshot() {
        return this.model.selectedSnapshot.get();
    }

    onSelectedSnapshotChanged(value: number) {
        this.setState({ selectedSnapshot: value })
    }
    onPresetChangedChanged(value: boolean) {
        this.setState({ presetChanged: value });
    }
    onPedalboardChanged(value: Pedalboard) {
        // boofs our current edit, oh well. we can't track property across a structural change.
        this.setState({
            snapshots: this.getCurrentSnapshots(),
            selectedSnapshot: this.getSelectedSnapshot()
        });
    }
    componentDidMount(): void {
        super.componentDidMount();
        this.model.pedalboard.addOnChangedHandler(this.onPedalboardChanged);
        this.model.selectedSnapshot.addOnChangedHandler(this.onSelectedSnapshotChanged);
        this.model.presetChanged.addOnChangedHandler(this.onPresetChangedChanged);
        this.setState({
            snapshots: this.getCurrentSnapshots(),
            selectedSnapshot: this.getSelectedSnapshot()
        });
    }

    componentWillUnmount(): void {
        super.componentWillUnmount();
        this.removeDragListeners();
        this.model.presetChanged.removeOnChangedHandler(this.onPresetChangedChanged);
        this.model.selectedSnapshot.removeOnChangedHandler(this.onSelectedSnapshotChanged);
        this.model.pedalboard.removeOnChangedHandler(this.onPedalboardChanged)

    }

    getCollapseButtons() {
        if (this.getPortraitOrientation()) {
            return document.documentElement.clientWidth < 550;
        } else {
            return document.documentElement.clientWidth < 800;
        }
    }
    getPortraitOrientation() {
        return document.documentElement.clientWidth * 2 < document.documentElement.clientHeight * 3;
    }

    getLargeText() {
        return document.documentElement.clientHeight > 700 && document.documentElement.clientWidth > 1000;
    }
    onSaveSnapshot(index: number) {
        let snapshot = this.state.snapshots[index];
        if (snapshot) {
            // no dialog required. just save it.
            this.handleSnapshotPropertyOk(
                index,
                snapshot.name,
                snapshot.color,
                false);
        } else {
            this.setState({
                editTitle: "",
                editColor: "",
                editId: index,
                snapshotPropertiesDialogOpen: true,
                editing: false
            });

        }

    }
    onEditSnapshot(index: number) {
        if (this.props.onEdit) {
            if (this.props.onEdit(index)) {
                return;
            }
        }
        let snapshot = this.state.snapshots[index];
        if (snapshot) {
            this.setState({
                editTitle: snapshot.name,
                editColor: snapshot.color,
                editId: index,
                snapshotPropertiesDialogOpen: true,
                editing: true
            });
        }
    }
    onWindowSizeChanged(width: number, height: number): void {
        this.setState(
            {
                portraitOrientation: this.getPortraitOrientation(),
                collapseButtons: this.getCollapseButtons(),
                largeText: this.getLargeText()
            }
        );
    }

    selectSnapshot(index: number) {
        this.model.selectSnapshot(index);
    }
    renderSnapshot(snapshot: Snapshot | null, index: number) {
        const isDragging = this.state.dragFromIndex === index;
        const isDropTarget = this.state.dragFromIndex !== -1
            && this.state.dragTargetIndex === index
            && this.state.dragTargetIndex !== this.state.dragFromIndex;
        return (
            <div key={"s" + index}
                ref={(element) => { this.slotRefs[index] = element; }}
                onPointerDown={(event) => { this.onSnapshotPointerDown(index, event); }}
                onClickCapture={(event) => { this.onSnapshotClickCapture(event); }}
                style={{
                    display: "flex",
                    flexGrow: 1,
                    flexBasis: 1,
                    minWidth: 0,
                    minHeight: 0,
                    touchAction: snapshot ? "none" : "auto",
                    cursor: snapshot ? (this.dragging && isDragging ? "grabbing" : "grab") : "default",
                    opacity: isDragging ? 0.45 : 1,
                    outline: isDropTarget ? "3px solid #64B5F6" : "none",
                    outlineOffset: 2,
                    borderRadius: 16,
                    transition: "opacity 120ms ease"
                }}
            >
                <SnapshotButton
                    snapshot={snapshot}
                    snapshotIndex={index}
                    collapseButtons={this.state.collapseButtons}
                    selected={this.state.selectedSnapshot === index}
                    largeText={this.state.largeText}
                    onEditSnapshot={(index) => { this.onEditSnapshot(index) }}
                    onSaveSnapshot={(index) => { this.onSaveSnapshot(index); }}
                    onSelectSnapshot={(index) => { this.model.selectSnapshot(index); }}
                />
            </div>
        );
    }


    handleRemoveSnapshot(snapshotId: number) {
        let snapshots = Snapshot.cloneSnapshots(this.state.snapshots);
        snapshots[snapshotId] = null;
        this.setState({
            snapshots: snapshots,
            snapshotPropertiesDialogOpen: false,
            selectedSnapshot: -1
        });
        this.model.setSnapshots(snapshots, -1);
        this.model.selectSnapshot(-1);
    }

    handleSnapshotPropertyOk(index: number, name: string, color: string, editing: boolean) {
        if (editing) {
            let snapshots = Snapshot.cloneSnapshots(this.state.snapshots);
            let snapshot = snapshots[index];
            if (snapshot) {
                snapshot.name = name;
                snapshot.color = color;
            }
            this.setState({
                snapshots: snapshots,
                snapshotPropertiesDialogOpen: false
            });
            this.model.setSnapshots(snapshots, -1);

        } else {
            let pedalboard = this.model.pedalboard.get();
            let newSnapshot = pedalboard.makeSnapshot();
            newSnapshot.name = name;
            newSnapshot.color = color;
            let snapshots = Snapshot.cloneSnapshots(this.state.snapshots);
            snapshots[index] = newSnapshot;
            this.setState({
                snapshots: snapshots,
                snapshotPropertiesDialogOpen: false
            });
            this.model.setSnapshots(snapshots, index, true);



        }
    }


    render() {
        let snapshots = this.state.snapshots;
        let selectedSnapshotIndex = this.state.selectedSnapshot;
        let canSaveScene = selectedSnapshotIndex >= 0
            && selectedSnapshotIndex < snapshots.length
            && snapshots[selectedSnapshotIndex] !== null;
        let statusColor = this.state.presetChanged
            ? (isDarkMode() ? "#FFB74D" : "#8A4B00")
            : (isDarkMode() ? "#A5D6A7" : "#2E7D32");
        return (
            <div style={{
                flex: "1 1 auto",
                height: this.props.panelHeight,
                overflow: "hidden", margin: 0,
                paddingLeft: 16, paddingRight: 16, paddingTop: 0, paddingBottom: 24,
                display: "flex", flexFlow: "column nowrap", alignContent: "stretch", justifyContent: "stretch"
            }}>
                <div style={{ display: "flex", alignItems: "center", gap: 8, marginBottom: 8, flex: "0 0 auto", minHeight: 36, flexWrap: "wrap" }}>
                    <Typography variant="body2" role="status" aria-live="polite" style={{ fontWeight: 600, color: statusColor }}>
                        {this.state.presetChanged ? "Unsaved changes" : "All changes saved"}
                    </Typography>
                    <div style={{ flex: "1 1 auto" }} />
                    <ButtonEx variant="outlined" color="primary" size="small" startIcon={<ContentCopyIcon />}
                        tooltip="Copy a scene from another preset into this or another preset"
                        aria-label="Copy scene between presets"
                        onClick={() => { this.setState({ copySnapshotDialogOpen: true }); }}
                        style={{ textTransform: "none", whiteSpace: "nowrap" }}>
                        Copy scene
                    </ButtonEx>
                    <ButtonEx variant="contained" color="primary" size="small" startIcon={<SaveIconOutline />}
                        tooltip="Save current sound to selected scene and write it to disk"
                        disabled={!canSaveScene}
                        aria-label="Save selected scene"
                        onClick={() => { if (canSaveScene) this.onSaveSnapshot(selectedSnapshotIndex); }}
                        style={{ textTransform: "none", whiteSpace: "nowrap" }}>
                        Save selected scene
                    </ButtonEx>
                </div>

                <div style={{
                    flexGrow: 1, flexShrink: 1, flexBasis: 1, minHeight: 0,

                    display: "flex",
                    flexFlow: this.state.portraitOrientation ?
                        "row nowrap" : "column nowrap",
                    alignItems: "stretch", gap: 8
                }}>
                    <div style={{
                        flexGrow: 1, flexShrink: 1, flexBasis: 1,
                        display: "flex",
                        flexFlow: this.state.portraitOrientation ?
                            "column nowrap"
                            : "row nowrap",
                        alignItems: "stretch", gap: 8
                    }}>
                        {this.renderSnapshot(snapshots[0], 0)}
                        {this.renderSnapshot(snapshots[1], 1)}
                        {this.renderSnapshot(snapshots[2], 2)}
                    </div>
                    <div style={{
                        flexGrow: 1, flexShrink: 1, flexBasis: 1,
                        display: "flex",
                        flexFlow: this.state.portraitOrientation ? "column nowrap" : "row nowrap", alignItems: "stretch", gap: 8
                    }}>
                        {this.renderSnapshot(snapshots[3], 3)}
                        {this.renderSnapshot(snapshots[4], 4)}
                        {this.renderSnapshot(snapshots[5], 5)}
                    </div>
                </div>
                <CopySnapshotDialog
                    open={this.state.copySnapshotDialogOpen}
                    onClose={() => { this.setState({ copySnapshotDialogOpen: false }); }}
                />
                {
                    this.state.snapshotPropertiesDialogOpen && (
                        <SnapshotPropertiesDialog
                            open={this.state.snapshotPropertiesDialogOpen}
                            name={this.state.editTitle}
                            color={this.state.editColor}
                            editing={this.state.editing}
                            snapshotIndex={this.state.editId}
                            onRemove={(snapshotId) => {
                                this.handleRemoveSnapshot(snapshotId);
                            }}
                            onClose={() => { this.setState({ snapshotPropertiesDialogOpen: false }); }}
                            onOk={(snapshotId, name, color, editing) => {
                                this.handleSnapshotPropertyOk(snapshotId, name, color, editing);
                            }}
                        />
                    )
                }
            </div>
        );
    }
}