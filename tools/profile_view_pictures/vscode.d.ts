// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Stands in for the VS Code types when the view is compiled for render.js, which gives the view its own small
// `vscode` module: the names the view uses, untyped.
declare module 'vscode' {
    export type CustomDocument = any;
    export type CustomReadonlyEditorProvider<T = any> = any;
    export type Uri = any;
    export type Webview = any;
    export type WebviewPanel = any;
    export const Uri: any;
    export const Position: any;
    export const Range: any;
    export const ViewColumn: any;
    export const commands: any;
    export const window: any;
    export const workspace: any;
}
