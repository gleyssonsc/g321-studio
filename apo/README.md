# Efeito de áudio do G321 Studio

O componente aplica as dez bandas e o pré-amplificador do Studio no motor de áudio do Windows, como efeito da saída física do G321 LIGHTSPEED. A interface envia a curva ao componente durante a reprodução. O código de áudio lê a configuração em segundo plano e faz uma transição curta quando a curva muda.

## Compilar no Windows

Use CMake, as ferramentas de C++ do Visual Studio e o SDK do Windows. Execute os comandos na raiz do repositório.

```powershell
cmake -S apo -B artifacts/g321-apo -A x64
cmake --build artifacts/g321-apo --config Release
ctest --test-dir artifacts/g321-apo -C Release --output-on-failure
dotnet build -c Release
```

## Instalador offline x64

Com PowerShell 7.3 ou superior e Inno Setup 6.7.3 ou superior, aponte o script para o DLL x64 compilado e o `ISCC.exe`.

```powershell
./installer/Build-NativeOfflineSetup.ps1 -ApoDll 'artifacts/g321-apo/Release/G321AudioEffect.dll' -InnoCompiler 'C:\Inno Setup\ISCC.exe'
```

O EXE fica em `dist/native-apo`. Para instalar, conecte o receptor G321 LIGHTSPEED, abra o EXE e aceite a elevação do Windows. O instalador registra o efeito próprio, habilita os aprimoramentos da saída do G321 e reinicia brevemente o áudio. Para remover, encerre o Studio pela bandeja e use Aplicativos instalados. O desinstalador restaura a configuração anterior da saída.

O instalador x64 foi verificado em reprodução compartilhada do Windows com a proteção de áudio padrão. A compatibilidade com reprodução de mídia protegida requer certificação do componente. [Registro de APOs no Windows](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)
