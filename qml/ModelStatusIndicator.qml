import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Ducktor
import Ducktor.Core

// "Selected model" footer for a task page: the display name of the model the task runs
// with, or "none" with a shortcut to the settings section where a model can be downloaded
// or selected. The selection is re-read on every catalog change (a revision bump), so the
// indicator follows downloads, imports, deletions and switches made in the settings.
RowLayout {
    id: indicator

    required property string capability

    // The active model of the capability; empty when none is installed. Reading the
    // revision makes the binding follow the catalog state, because selectedModel is an
    // invokable and cannot be tracked directly.
    readonly property string modelId: {
        Models.revision
        Models.selectedModel(indicator.capability)
    }

    signal chooseRequested()

    // Display name of a model of this capability; the id if the catalog has no name.
    function modelName(id) {
        const list = Models.installedModels(indicator.capability)
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === id)
                return list[i].name
        return id
    }

    spacing: 8

    Label {
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        text: indicator.modelId === ""
              ? qsTr("Selected model: none")
              : qsTr("Selected model: %1").arg(indicator.modelName(indicator.modelId))
        color: Theme.mutedText
        elide: Text.ElideRight
        Accessible.role: Accessible.StatusBar
    }
    Button {
        visible: indicator.modelId === ""
        text: qsTr("Choose a model")
        onClicked: indicator.chooseRequested()
    }
}
