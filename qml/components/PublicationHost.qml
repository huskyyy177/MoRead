import QtQuick

// Own the child HWND only while the EPUB pane is in publisher mode.
// Native WebView2 content must remain below the host's local toolbar.
WindowContainer {
    id: root
    objectName: "publicationHost"
    required property var engine
    signal dismissed()
    function finish() {
        if (window) window.exitLayout()
    }
    window: PublicationWindow {
        engine: root.engine
        embedded: true
        onReturned: { root.visible=false; root.dismissed() }
    }
}
