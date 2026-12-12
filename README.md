# Porta de Pets

Protótipo de visão computacional para uma portinhola residencial. A UNIHIKER K10
executa o detector pré-treinado **CatFaceDetectMN03** diretamente na placa. O
aplicativo para notebook exibe a câmera, o resultado do teste e as fotos do
microSD. O ensaio demonstrativo registrou uma detecção positiva com uma foto
frontal de gato diante da lente.

## Componentes

- UNIHIKER K10 com câmera integrada e cabo USB de dados.
- Cartão microSD FAT32 para a coleta de fotos.
- Notebook com Python 3.12, Git e PlatformIO Core.
- Wi-Fi de 2,4 GHz para a prévia pela rede local. O teste também funciona via USB.

## Gravar a K10

1. Clone este repositório e abra a pasta do projeto.
2. Conecte a placa com um cabo de dados. Use `pio device list` para identificar a porta.
3. Compile com `pio run` e grave com `pio run -t upload --upload-port COM4`.
   Troque `COM4` pela porta da sua placa. O upload substitui o firmware instalado.

O PlatformIO obtém o pacote da DFRobot indicado em `platformio.ini`.
Os pesos do detector acompanham esse SDK e são vinculados durante a compilação.

## Abrir o aplicativo no Windows

Com a pasta do projeto aberta no PowerShell, execute:

```powershell
py -3.12 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
.\.venv\Scripts\python.exe triagem.py
```

Na aba **Câmera**, selecione **UNIHIKER K10**, informe a porta USB e clique em
**Iniciar prévia**. Para usar sem cabo de dados, selecione **Configurar Wi-Fi**
com a placa ligada por USB, informe a rede e depois escolha **K10 por Wi-Fi**.
Na rede local, o notebook e a placa precisam estar na mesma rede. Mantenha a
placa alimentada ao remover o cabo de dados.

## Reproduzir a demonstração

1. Na aba **Câmera**, clique em **Teste de gato**. Também é possível ativar o
   teste no menu da K10 usando os botões **A**, **B** e **A+B**.
2. Mostre à lente uma foto frontal de gato, em ambiente bem iluminado. O
   aplicativo ou a tela da placa deve informar **Gato detectado** quando
   o modelo reconhecer o rosto.
3. Clique em **Encerrar teste** para voltar à captura por movimento.
4. Abra **Triagem de fotos** para consultar o cartão. O intervalo mínimo entre
   tentativas automáticas de captura é de cinco segundos.

A abertura mecânica da porta, a avaliação de caça na boca e o aviso luminoso
estão previstos em etapas futuras. A demonstração com fotografia verifica o
fluxo de visão e não estabelece métricas de acurácia com animais em movimento.

O pacote público contém apenas código e instruções de execução. A função
experimental de acesso à internet permanece desativada sem provisionamento.
Para a reprodução, use USB ou Wi-Fi local.

## Referências

- [Documentação da UNIHIKER K10](https://wiki.dfrobot.com/dfr0992-en/)
- [Exemplos Arduino e PlatformIO](https://www.unihiker.com/wiki/K10/Examples/examples_arduinoide/)
