# G321 Studio

Aplicativo independente e não oficial para uso com o headset Logitech G G321 LIGHTSPEED. Oferece equalizador de 10 bandas com presets, retorno de voz com volume ajustável e leitura da porcentagem de bateria. O projeto é mantido sem afiliação, patrocínio ou endosso da Logitech. [Headset compatível](https://www.logitechg.com/pt-br/shop/p/g321.981-001562)

## Download para Windows

[![Baixar o instalador offline para Windows x64](docs/baixar-instalador.svg)](https://github.com/gleyssonsc/g321-studio/releases/download/v1.0.6/G321-Studio-Setup-1.0.6-Native-x64.exe)

[Política de assinatura de código (Code signing policy)](docs/code-signing-policy.md)

Requer Windows 10 (versão 2004 ou posterior) ou Windows 11, em x64. O EXE inclui o runtime .NET e o efeito de áudio do G321 Studio para instalação offline. [Versão 1.0.6](https://github.com/gleyssonsc/g321-studio/releases/tag/v1.0.6) · [SHA-256](https://github.com/gleyssonsc/g321-studio/releases/download/v1.0.6/SHA256SUMS.txt) · [Atestação de procedência](https://github.com/gleyssonsc/g321-studio/releases/download/v1.0.6/G321-Studio-Setup-1.0.6-Native-x64.exe.sigstore.json)

![G321 Studio com a interface em grafite, saída LIGHTSPEED e o equalizador ligado no preset Jogos](docs/interface.png)

*Interface da versão 1.0.6 com valores de exemplo.*

## Configuração rápida do EQ em LIGHTSPEED

1. **Conecte um receptor G321 LIGHTSPEED** e ligue o fone.
2. **Abra o instalador** na conta que vai usar o Studio e aceite o pedido de administrador. O Setup instala o APO próprio e habilita os aprimoramentos nessa saída.
3. **Selecione o G321 como saída** no Windows ou no jogo.
4. **Abra o G321 Studio pela bandeja.** Na primeira instalação, o EQ começa ligado no preset **Plano**. Escolha **Jogos** ou **Graves** para ouvir a mudança.

## Instalação e ajustes

No instalador, escolha **Português (Brasil)** ou **English**. Mantenha selecionada a opção **Iniciar o G321 Studio na bandeja ao entrar no Windows** para abrir o app junto com o Windows.

Para atualizar de uma versão anterior, use **Sair** no menu da bandeja, desinstale o G321 Studio em **Aplicativos instalados** e execute o novo instalador. Suas preferências ficam salvas. O instalador reinicia brevemente o serviço de áudio ao configurar o APO. O efeito foi testado no Windows 11 x64 com áudio em modo compartilhado. [Documentação do APO](apo/README.md)

Arraste os pontos da curva ou use os controles circulares para ajustar as bandas. O pré-amplificador ajusta o ganho geral entre **−18 dB e +12 dB**. Ao editar uma banda ou o pré-amplificador, o app armazena os ajustes em **Personalizado**. O EQ também se aplica ao áudio do retorno de voz nessa saída.

## Retorno de voz

Escolha a saída e o microfone do G321, ligue a chave **Retorno de voz** e ajuste o volume. Em LIGHTSPEED, ambos precisam pertencer ao mesmo receptor USB. Se os dispositivos forem desconectados, o retorno pausa e volta quando o par estiver disponível, desde que a chave continue ligada.

Com o APO próprio ativo na saída LIGHTSPEED, o Studio mistura o retorno diretamente no efeito de áudio. Se essa rota estiver indisponível, usa a reprodução compartilhada. O slider de volume mantém os mesmos ajustes e a aba exibe apenas o rótulo **Volume**.

## Bandeja e ativação automática

O G321 Studio inicia na bandeja do Windows. Para mostrar a janela, clique duas vezes no ícone ou selecione **Abrir G321 Studio** no menu da bandeja. O **X** e o botão de minimizar recolhem a janela. O EQ e o retorno de voz continuam funcionando se estiverem ligados. Para encerrar o aplicativo, use **Sair** no menu da bandeja.

O Studio lembra o último preset, os ajustes personalizados e o estado das chaves de EQ e retorno de voz ao reconectar o fone ou reabrir o app. Com o APO configurado, o EQ retoma o preset salvo quando o G321 responde em LIGHTSPEED e a chave está ligada.

## Bateria

Com o G321 em LIGHTSPEED, o app lê a porcentagem de bateria informada pelo receptor USB. Se essa leitura estiver indisponível e o G321 estiver conectado por Bluetooth, o app procura o nível informado pelo Windows ou pelo serviço Bluetooth de bateria.

A leitura é atualizada automaticamente e pode ser solicitada em **Atualizar dispositivos**. Quando a porcentagem está indisponível, o app exibe um traço.

## Privacidade

O retorno de voz usa o microfone enquanto a chave estiver ligada e o par de áudio estiver disponível, inclusive após reabrir o app. O áudio fica em memória para reprodução local. O G321 Studio não grava nem transmite esse áudio. O app guarda as preferências de EQ, o estado das chaves, o volume do retorno e os identificadores dos dispositivos de áudio selecionados em `%LOCALAPPDATA%\G321 Studio\settings.json`.

Ao relatar um problema, oculte nomes de usuário, caminhos pessoais, números de série e identificadores de dispositivos antes de compartilhar registros, capturas de tela ou diagnósticos.

## Compilar

Use o SDK .NET 10 para gerar o executável x64 em `dist`.

```powershell
dotnet publish -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true -p:EnableCompressionInSingleFile=true -p:DebugType=None -o dist
```

Para compilar o APO e montar o instalador offline, siga as instruções do projeto nativo. O script gera o EXE x64 em `dist/native-apo`. [Compilar o instalador offline](apo/README.md)

### Assinatura para distribuição no GitHub

O instalador está sem assinatura Authenticode e o SmartScreen pode pedir confirmação. Use o arquivo `SHA256SUMS.txt` da release para conferir a integridade do EXE. [Política de assinatura de código](docs/code-signing-policy.md)

## Licenças e marcas

O código e a documentação originais do G321 Studio usam a [licença MIT](LICENSE). Os componentes de terceiros seguem suas próprias licenças. O ícone e as marcas da Logitech ficam fora da licença MIT.

- O NAudio usa a licença MIT. O arquivo de licença está no repositório e também é instalado na pasta **Licenças**, junto com os avisos do .NET e do Windows Desktop. [Licença do NAudio](installer/NAudio-LICENSE.txt)

Logitech, Logitech G e LIGHTSPEED são marcas comerciais ou registradas da Logitech Europe S.A. ou de suas afiliadas nos Estados Unidos ou em outros países. [Diretrizes de marcas da Logitech](https://www.logitech.com/en-us/tos/trademark-guidelines)
