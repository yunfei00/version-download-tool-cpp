#ifndef AppVersion
  #define AppVersion "0.3.3"
#endif
#ifndef ReleaseBaseName
  #define ReleaseBaseName "VersionDownloadTool-v" + AppVersion + "-win64"
#endif

[Setup]
AppName=VersionDownloadTool
AppVersion={#AppVersion}
DefaultDirName={autopf}\VersionDownloadTool
DefaultGroupName=VersionDownloadTool
OutputDir=..\dist
OutputBaseFilename={#ReleaseBaseName}-Setup
Compression=lzma
SolidCompression=yes

[Languages]
Name: "chinesesimp"; MessagesFile: "compiler:Default.isl"

[Files]
Source: "..\package\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\版本下载工具"; Filename: "{app}\VersionDownloadTool.exe"
Name: "{commondesktop}\版本下载工具"; Filename: "{app}\VersionDownloadTool.exe"

[Run]
Filename: "{app}\VersionDownloadTool.exe"; Description: "启动版本下载工具"; Flags: nowait postinstall skipifsilent
