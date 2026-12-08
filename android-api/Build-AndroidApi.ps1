param(
 [string]$Sdk = "$env:LOCALAPPDATA/Android/Sdk",
 [string]$Jdk = 'C:/Program Files/Java/jdk-25'
)
$ErrorActionPreference='Stop'
[Console]::InputEncoding=[System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding=[System.Text.UTF8Encoding]::new($false)
$OutputEncoding=[Console]::OutputEncoding
$PSStyle.OutputRendering='PlainText'
$root=Split-Path -Parent $PSScriptRoot
$build=Join-Path $root 'work/wifi-power/android-api'
$tools=Join-Path $Sdk 'build-tools/36.1.0'
$android=Join-Path $Sdk 'platforms/android-36/android.jar'
$env:JAVA_HOME=$Jdk
$env:JAVA_TOOL_OPTIONS='-Dfile.encoding=UTF-8 -Dsun.stdout.encoding=UTF-8 -Dsun.stderr.encoding=UTF-8 -Duser.language=en -Duser.country=US'
$env:PATH=(Join-Path $Jdk 'bin')+';'+$env:PATH
foreach($dir in @($build,"$build/classes","$build/dex","$build/keys")){New-Item -ItemType Directory -Path $dir -Force | Out-Null}
function Invoke-Checked([string]$Exe,[string[]]$Arguments){& $Exe @Arguments;if($LASTEXITCODE -ne 0){throw "Android API build failed: $Exe ($LASTEXITCODE)"}}
Invoke-Checked "$Jdk/bin/javac.exe" @('-encoding','UTF-8','-source','8','-target','8','-bootclasspath',$android,'-d',"$build/classes","$PSScriptRoot/src/com/perfcat/battery/BatteryProvider.java","$PSScriptRoot/src/com/perfcat/battery/BatteryLeaseService.java")
$testClasses=Join-Path $build 'test-classes'
New-Item -ItemType Directory -Path $testClasses -Force | Out-Null
Invoke-Checked "$Jdk/bin/javac.exe" @('-cp',"$build/classes",'-d',$testClasses,"$PSScriptRoot/tests/BatteryCallerTest.java")
Invoke-Checked "$Jdk/bin/java.exe" @('-cp',"$testClasses;$build/classes",'com.perfcat.battery.BatteryCallerTest')
Invoke-Checked "$Jdk/bin/jar.exe" @('cf',"$build/classes.jar",'-C',"$build/classes",'.')
Invoke-Checked "$tools/d8.bat" @('--min-api','29','--lib',$android,'--output',"$build/dex","$build/classes.jar")
Invoke-Checked "$tools/aapt2.exe" @('link','-o',"$build/unsigned.apk",'-I',$android,'--manifest',"$PSScriptRoot/AndroidManifest.xml")
Invoke-Checked "$Jdk/bin/jar.exe" @('uf',"$build/unsigned.apk",'-C',"$build/dex",'classes.dex')
Invoke-Checked "$tools/zipalign.exe" @('-f','-P','16','4',"$build/unsigned.apk","$build/aligned.apk")
$key="$build/keys/perfcat-battery.jks"
$passwordFile="$build/keys/password.txt"
if(!(Test-Path -LiteralPath $key)){
 $password=[Convert]::ToHexString([Security.Cryptography.RandomNumberGenerator]::GetBytes(32))
 [IO.File]::WriteAllText($passwordFile,$password,[Text.UTF8Encoding]::new($false))
 Invoke-Checked "$Jdk/bin/keytool.exe" @('-genkeypair','-keystore',$key,'-storepass:file',$passwordFile,'-keypass:file',$passwordFile,'-alias','perfcat-battery','-dname','CN=PerfCat Battery Helper','-keyalg','RSA','-keysize','3072','-validity','3650','-storetype','JKS')
}
$output="$root/android-helper/build/android-arm64/perfcat-battery.apk"
Invoke-Checked "$tools/apksigner.bat" @('sign','--ks',$key,'--ks-pass',"file:$passwordFile",'--ks-key-alias','perfcat-battery','--out',$output,"$build/aligned.apk")
Invoke-Checked "$tools/apksigner.bat" @('verify','--verbose','--print-certs',$output)
Get-FileHash -LiteralPath $output -Algorithm SHA256
