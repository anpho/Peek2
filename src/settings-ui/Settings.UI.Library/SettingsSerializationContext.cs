// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

using System.Text.Json.Serialization;
using SettingsUILibrary = Settings.UI.Library;

namespace Microsoft.PowerToys.Settings.UI.Library
{
    /// <summary>
    /// JSON serialization context for the Peek-only build.
    /// </summary>
    [JsonSourceGenerationOptions(
        WriteIndented = false,
        DefaultIgnoreCondition = JsonIgnoreCondition.Never,
        IncludeFields = true)]
    [JsonSerializable(typeof(PeekSettings))]
    [JsonSerializable(typeof(PeekProperties))]
    [JsonSerializable(typeof(SettingsUILibrary.PeekPreviewSettings))]
    [JsonSerializable(typeof(BoolProperty))]
    [JsonSerializable(typeof(IntProperty))]
    [JsonSerializable(typeof(HotkeySettings))]
    public partial class SettingsSerializationContext : JsonSerializerContext
    {
    }
}
