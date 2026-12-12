# Auditar a imagem preparada da v57 no Linux x86-64

A partir da raiz do repositório, com GCC, G++, Node.js e o utilitário timeout instalados, execute

```sh
sh xbox/tests/run-native.sh "/caminho/probe (51).log" "/caminho/boot-linked.bin"
```

Os dois arquivos ficam fora do repositório. O segundo argumento é opcional. Com apenas o log, a suíte roda os testes nativos e cria uma tabela sintética descartável para verificar o auditor. A tabela usa os nomes registrados no log e inventa posições, tipos e ligações. A saída desse teste não mede quantas importações a imagem real resolveria.

Com os dois argumentos, a última etapa lê as tabelas G3PROBE5 em modo somente leitura. Ela verifica os tamanhos, os índices e nomes das 553 pendências, o endereço de entrada, o primeiro inicializador e as contagens da v57. Não mapeia nem executa a carga útil. O tamanho do arquivo e a coincidência dos metadados não autenticam o conteúdo da imagem.

A classificação usa o resolvedor do diagnóstico compilado no PC. A disponibilidade dos temporizadores depende da calibração do PC. O campo `previously-pending-bound` conta índices da lista antiga cujas referências possuem destino no runtime ou em um módulo vinculado. Uma única referência sem destino mantém o índice pendente. As linhas `Static` discriminam referências de função e de dados. A auditoria rejeita uma ligação de dados na 673, referências de heap ausentes e gravações de oito bytes que se sobrepõem às do heap.

Uma auditoria concluída pode ter pendências. Para confirmar a execução da 673, ainda é preciso observar no diagnóstico a entrada e o retorno de `sceLibcHeapGetTraceInfo` após o registro do heap. A comparação de dois logs reais continua disponível com

```sh
node xbox/tests/probe-regression.cjs "/caminho/probe (51).log" "/caminho/novo-probe.log"
```
